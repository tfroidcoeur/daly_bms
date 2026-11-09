#include "bms_can.h"

#include <inttypes.h>
#include <string.h>

#include "board.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "twai_link.h"

static const char *TAG = "twai";

/*
 * The link holding controller 0 outside a Victron slot: the pack bus while it
 * is up, NULL once stopped or if it failed to start. A link that could not be
 * closed mid-recovery stays here (see twai_link_stop).
 */
static can_link_t *s_packs;

/*
 * Accept only BMS responses: priority 0x18 (bits 24-28) and destination
 * 0x40 (bits 8-15), with the command byte and source address left free.
 */
static const can_link_filter_t DALY_FILTER = {
    .id   = (0x18u << 24) | (0x40u << 8),
    .mask = 0x1F00FF00u,
    .ext  = true,
};

static bool start_packs(void)
{
    const twai_link_config_t cfg = {
        .tx_gpio      = BOARD_CAN_TX,
        .rx_gpio      = BOARD_CAN_RX,
        .bitrate      = 250000,
        .listen_only  = false,   /* we send the Daly requests */
        .filter       = &DALY_FILTER,
        .controller   = 0,
        .rx_queue_len = 32,      /* a 0x95 burst is 6 frames back to back */
        .tx_queue_len = 8,
    };
    can_link_t *l;
    if (!twai_link_open(&l, &cfg)) {
        return false;
    }
    s_packs = l;
    return true;
}

bool twai_link_start(void)
{
    if (!start_packs()) {
        return false;
    }
    ESP_LOGI(TAG, "up at 250 kbit/s on TX=%d RX=%d", BOARD_CAN_TX, BOARD_CAN_RX);
    return true;
}

/*
 * The driver cannot be uninstalled mid-recovery. The link is then kept, as the
 * old code kept the installed driver: stats and recover go on working on it,
 * and a later stop succeeds once the recovery has finished.
 */
void twai_link_stop(void)
{
    if (twai_link_close(s_packs)) {
        s_packs = NULL;
    }
}

static bool send_on(can_link_t *l, uint32_t id, bool ext, const uint8_t *data,
                    uint8_t len)
{
    if (l == NULL) {
        return false;
    }
    can_frame_t f;
    memset(&f, 0, sizeof f);
    f.id  = id;
    f.ext = ext;
    f.len = len > 8 ? 8 : len;
    memcpy(f.data, data, f.len);
    /* Never blocks the main loop on a stalled bus. */
    return can_link_send(l, &f);
}

#ifdef CONFIG_BMS_VICTRON_SEPARATE_BUS

/* Two frames take about 0.5 ms at 500 kbit/s; this only ends a slot nobody ACKs. */
#define VICTRON_SLOT_US  5000
/* An unanswered slot is logged once per this many. */
#define VICTRON_WARN_EVERY 60

/*
 * Uninstalling the driver only disables the TX pin's output, and a
 * transceiver's D left floating can read as dominant. The bus not in use is
 * held recessive by plain GPIO until the driver claims the pin again.
 */
static void hold_recessive(gpio_num_t pin)
{
    gpio_set_level(pin, 1);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
}

/*
 * Send-only: nothing should reach the receive queue. The narrowest filter a
 * can_link_filter_t can express is the one all-ones extended identifier,
 * which nothing on a Victron bus sends.
 */
static const can_link_filter_t VICTRON_NONE = {
    .id   = 0x1FFFFFFFu,
    .mask = 0x1FFFFFFFu,
    .ext  = true,
};

bool twai_link_send_victron(const can_frame_out_t *f, uint8_t n)
{
    const twai_link_config_t cfg = {
        .tx_gpio      = BOARD_VICTRON_TX,
        .rx_gpio      = BOARD_VICTRON_RX,
#ifdef CONFIG_BMS_VICTRON_BITRATE_250K
        .bitrate      = 250000,
#else
        .bitrate      = 500000,
#endif
        .listen_only  = false,
        .filter       = &VICTRON_NONE,
        .controller   = 0,
        .rx_queue_len = 1,
        .tx_queue_len = 8,
    };
    static uint32_t unanswered;

    twai_link_stop();
    hold_recessive(BOARD_CAN_TX);
    can_link_t *v;
    bool ok = twai_link_open(&v, &cfg);
    if (ok) {
        for (uint8_t i = 0; i < n; i++) {
            ok = send_on(v, f[i].id, f[i].ext, f[i].data, f[i].len) && ok;
        }
        /*
         * A frame stays pending until it completes. Nobody on the bus to
         * ACK it - the controller off, the cable out - and the controller
         * retransmits forever, so the wait is bounded; closing the link
         * below drops whatever is left.
         */
        const int64_t until = esp_timer_get_time() + VICTRON_SLOT_US;
        while (twai_link_tx_pending(v) > 0) {
            if (esp_timer_get_time() >= until) {
                ok = false;
                break;
            }
            esp_rom_delay_us(50);
        }
        if (!twai_link_close(v)) {
            /*
             * Bus-off recovery under way on the Victron bus. The old code
             * left that driver installed and recovered it through the same
             * calls as the pack bus; so does this.
             */
            s_packs = v;
        }
    }
    hold_recessive(BOARD_VICTRON_TX);
    if (!ok && unanswered++ % VICTRON_WARN_EVERY == 0) {
        ESP_LOGW(TAG, "victron bus: frames not acknowledged (%" PRIu32 " slots)",
                 unanswered);
    }

    /* Back to the packs whatever happened: they are what the screen shows. */
    if (!start_packs()) {
        ESP_LOGE(TAG, "could not return to the pack bus");
    }
    return ok;
}

#else

bool twai_link_send_victron(const can_frame_out_t *f, uint8_t n)
{
    bool ok = true;
    for (uint8_t i = 0; i < n; i++) {
        ok = twai_link_send(f[i].id, f[i].ext, f[i].data, f[i].len) && ok;
    }
    return ok;
}

#endif /* CONFIG_BMS_VICTRON_SEPARATE_BUS */

bool twai_link_send(uint32_t id, bool ext, const uint8_t *data, uint8_t len)
{
    return send_on(s_packs, id, ext, data, len);
}

bool twai_link_recv(uint32_t *ext_id, uint8_t *data, uint8_t *len)
{
    /* The link skips anything the Daly filter does not match - including the
     * standard-ID frames the hardware filter cannot keep out - so whatever
     * comes back is an extended frame. */
    can_frame_t f;
    if (s_packs == NULL || !can_link_recv(s_packs, &f)) {
        return false;
    }
    *ext_id = f.id;
    *len    = f.len;
    memcpy(data, f.data, 8);
    return true;
}

void twai_link_stats(uint32_t *tx_failed, uint32_t *rx_missed,
                     uint32_t *bus_errors, bool *needs_recovery)
{
    *tx_failed      = 0;
    *rx_missed      = 0;
    *bus_errors     = 0;
    *needs_recovery = false;

    if (s_packs == NULL) {
        return;   /* not up; the caller keeps its zeros */
    }
    can_link_stats_t s;
    can_link_get_stats(s_packs, &s);
    *tx_failed      = s.tx_failed;
    *rx_missed      = s.rx_overruns;
    *bus_errors     = s.bus_errors;
    *needs_recovery = s.bus_off;
}

void twai_link_recover(void)
{
    if (s_packs != NULL) {
        can_link_recover(s_packs);
    }
}
