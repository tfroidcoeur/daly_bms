#include "twai_link.h"

#include <string.h>

#include "driver/twai.h"
#include "esp_log.h"
#include "soc/soc_caps.h"

static const char *TAG = "twai";

struct can_link {
    bool               reserved;   /* this controller belongs to an open link */
    bool               up;         /* driver installed */
    twai_handle_t      h;
    twai_link_config_t cfg;        /* cfg.filter points at `filter` below */
    can_link_filter_t  filter;
    uint32_t           rx_frames, tx_frames;
};

static struct can_link s_links[SOC_TWAI_CONTROLLER_NUM];

static bool timing_for(uint32_t bitrate, twai_timing_config_t *t)
{
    switch (bitrate) {
    case 125000: { const twai_timing_config_t c = TWAI_TIMING_CONFIG_125KBITS(); *t = c; return true; }
    case 250000: { const twai_timing_config_t c = TWAI_TIMING_CONFIG_250KBITS(); *t = c; return true; }
    case 500000: { const twai_timing_config_t c = TWAI_TIMING_CONFIG_500KBITS(); *t = c; return true; }
    case 1000000: { const twai_timing_config_t c = TWAI_TIMING_CONFIG_1MBITS(); *t = c; return true; }
    default: return false;
    }
}

/*
 * Single-filter mode compares against the identifier left-aligned in a
 * 32-bit word: an extended ID sits in bits 31..3 (then RTR in bit 2), a
 * standard one in bits 31..21 (then RTR and the first two data bytes). The
 * TWAI mask is inverted: a 1 bit means "do not care", so everything below the
 * identifier, RTR included, is left free.
 */
static twai_filter_config_t to_twai_filter(const can_link_filter_t *f)
{
    if (f == NULL) {
        const twai_filter_config_t all = TWAI_FILTER_CONFIG_ACCEPT_ALL();
        return all;
    }
    const uint32_t full  = f->ext ? 0x1FFFFFFFu : 0x7FFu;
    const unsigned shift = f->ext ? 3 : 21;
    const uint32_t mask  = f->mask & full;
    const twai_filter_config_t t = {
        .acceptance_code = (f->id & mask) << shift,
        .acceptance_mask = ~(mask << shift),
        .single_filter   = true,
    };
    return t;
}

static bool filter_match(const can_link_filter_t *f, const twai_message_t *m)
{
    if (f == NULL) {
        return true;
    }
    const uint32_t full = f->ext ? 0x1FFFFFFFu : 0x7FFu;
    const uint32_t mask = f->mask & full;
    return (bool)m->extd == f->ext && ((m->identifier ^ f->id) & mask) == 0;
}

/* Install and start with l->cfg. Pins, timing and filter are all fixed at
 * install time, which is why a bit rate change is a full reinstall. */
static bool install(struct can_link *l)
{
    twai_timing_config_t t;
    if (!timing_for(l->cfg.bitrate, &t)) {
        ESP_LOGE(TAG, "unsupported bit rate %lu", (unsigned long)l->cfg.bitrate);
        return false;
    }
    const twai_filter_config_t f = to_twai_filter(l->cfg.filter);
    const twai_general_config_t g = {
        .controller_id   = l->cfg.controller,
        .mode            = l->cfg.listen_only ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL,
        .tx_io           = (gpio_num_t)l->cfg.tx_gpio,
        .rx_io           = (gpio_num_t)l->cfg.rx_gpio,
        .clkout_io       = TWAI_IO_UNUSED,
        .bus_off_io      = TWAI_IO_UNUSED,
        .tx_queue_len    = l->cfg.tx_queue_len,
        .rx_queue_len    = l->cfg.rx_queue_len,
        .alerts_enabled  = TWAI_ALERT_ALL,
        .clkout_divider  = 0,
        .intr_flags      = ESP_INTR_FLAG_LEVEL1,
    };

    esp_err_t err = twai_driver_install_v2(&g, &t, &f, &l->h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "twai_driver_install: %s", esp_err_to_name(err));
        return false;
    }
    err = twai_start_v2(l->h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "twai_start: %s", esp_err_to_name(err));
        twai_driver_uninstall_v2(l->h);
        return false;
    }
    l->up = true;
    return true;
}

/*
 * Stop and uninstall. The driver only uninstalls from STOPPED or BUS_OFF, so
 * this fails while recovery is in progress (RECOVERING). The handle is then
 * kept: the driver object still exists, and dropping it would leave the
 * controller impossible to install again until a reboot.
 */
static bool uninstall(struct can_link *l)
{
    if (!l->up) {
        return true;
    }
    twai_stop_v2(l->h);   /* fails in bus-off, where uninstall is allowed anyway */
    if (twai_driver_uninstall_v2(l->h) != ESP_OK) {
        return false;
    }
    l->up = false;
    l->h  = NULL;
    return true;
}

/* Not thread-safe: see the ownership rules in twai_link.h. */
bool twai_link_open(can_link_t **out, const twai_link_config_t *cfg)
{
    *out = NULL;
    if (cfg->controller < 0 || cfg->controller >= SOC_TWAI_CONTROLLER_NUM) {
        ESP_LOGE(TAG, "no TWAI controller %d", cfg->controller);
        return false;
    }
    struct can_link *l = &s_links[cfg->controller];
    if (l->reserved) {
        ESP_LOGE(TAG, "TWAI controller %d already open", cfg->controller);
        return false;
    }

    memset(l, 0, sizeof *l);
    l->cfg = *cfg;
    if (cfg->filter) {
        l->filter     = *cfg->filter;
        l->cfg.filter = &l->filter;
    }
    if (cfg->listen_only) {
        l->cfg.tx_queue_len = 0;   /* nothing may be sent; no queue */
    }
    if (!install(l)) {
        return false;
    }
    l->reserved = true;
    *out = l;
    return true;
}

bool twai_link_close(can_link_t *l)
{
    if (l == NULL) {
        return true;
    }
    if (!uninstall(l)) {
        return false;   /* still reserved and up: stats/recover keep working */
    }
    l->reserved = false;
    return true;
}

bool twai_link_set_bitrate(can_link_t *l, uint32_t bitrate)
{
    twai_timing_config_t t;
    if (l == NULL || !l->reserved) {
        return false;
    }
    if (!timing_for(bitrate, &t)) {
        ESP_LOGE(TAG, "unsupported bit rate %lu", (unsigned long)bitrate);
        return false;
    }
    if (!uninstall(l)) {
        return false;   /* still up at the old rate */
    }
    l->cfg.bitrate = bitrate;
    return install(l);
}

uint32_t twai_link_tx_pending(can_link_t *l)
{
    twai_status_info_t s;
    if (!l->up || twai_get_status_info_v2(l->h, &s) != ESP_OK) {
        return 0;
    }
    return s.msgs_to_tx;
}

bool can_link_send(can_link_t *l, const can_frame_t *fr)
{
    if (!l->up) {
        return false;
    }
    twai_message_t m;
    memset(&m, 0, sizeof m);
    m.identifier       = fr->id & (fr->ext ? 0x1FFFFFFFu : 0x7FFu);
    m.extd             = fr->ext;
    m.data_length_code = fr->len > 8 ? 8 : fr->len;
    memcpy(m.data, fr->data, m.data_length_code);

    if (twai_transmit_v2(l->h, &m, 0) != ESP_OK) {
        return false;
    }
    l->tx_frames++;
    return true;
}

bool can_link_recv(can_link_t *l, can_frame_t *fr)
{
    if (!l->up) {
        return false;
    }
    /*
     * Callers drain with `while (can_link_recv(...))`, so a frame the filter
     * does not want must be skipped rather than reported as "queue empty" -
     * otherwise one stray frame ends the pass and strands the backlog.
     * Bounded by the queue length so a busy bus cannot keep us here.
     */
    const uint32_t max = l->cfg.rx_queue_len > 0 ? l->cfg.rx_queue_len : 1;
    for (uint32_t i = 0; i < max; i++) {
        twai_message_t m;
        memset(&m, 0, sizeof m);   /* twai_receive fills only DLC bytes */
        if (twai_receive_v2(l->h, &m, 0) != ESP_OK) {
            return false;
        }
        if (m.rtr || !filter_match(l->cfg.filter, &m)) {
            continue;   /* a can_link never delivers remote frames */
        }
        fr->id  = m.identifier;
        fr->ext = m.extd;
        fr->len = m.data_length_code > 8 ? 8 : m.data_length_code;
        memcpy(fr->data, m.data, 8);
        l->rx_frames++;
        return true;
    }
    return false;   /* a queue's worth skipped; the rest waits for the next call */
}

void can_link_get_stats(can_link_t *l, can_link_stats_t *out)
{
    memset(out, 0, sizeof *out);

    twai_status_info_t s;
    if (!l->up || twai_get_status_info_v2(l->h, &s) != ESP_OK) {
        return;
    }
    out->rx_frames   = l->rx_frames;
    out->tx_frames   = l->tx_frames;
    out->tx_failed   = s.tx_failed_count;
    out->rx_overruns = s.rx_missed_count;
    out->bus_errors  = s.bus_error_count;
    out->tec         = s.tx_error_counter > 255 ? 255 : (uint8_t)s.tx_error_counter;
    out->rec         = s.rx_error_counter > 255 ? 255 : (uint8_t)s.rx_error_counter;
    /* STOPPED counts: that is where initiate_recovery leaves the controller,
     * and nothing else here leaves an installed driver stopped. */
    out->bus_off = s.state == TWAI_STATE_BUS_OFF || s.state == TWAI_STATE_STOPPED;
}

bool can_link_recover(can_link_t *l)
{
    twai_status_info_t s;
    if (!l->up || twai_get_status_info_v2(l->h, &s) != ESP_OK) {
        return false;
    }

    /*
     * Recovery is two steps and the first one is asynchronous.
     * twai_initiate_recovery waits for 128 bus-free occurrences and then
     * leaves the controller STOPPED, not running - so without the start
     * below, a single transient bus fault silences CAN until a power cycle.
     */
    if (s.state == TWAI_STATE_BUS_OFF) {
        ESP_LOGW(TAG, "bus-off; initiating recovery");
        if (twai_initiate_recovery_v2(l->h) != ESP_OK) {
            ESP_LOGE(TAG, "twai_initiate_recovery failed");
            return false;
        }
    } else if (s.state == TWAI_STATE_STOPPED) {
        if (twai_start_v2(l->h) == ESP_OK) {
            ESP_LOGI(TAG, "bus recovered; running again");
        } else {
            ESP_LOGE(TAG, "twai_start after recovery failed");
            return false;
        }
    }
    return true;
}
