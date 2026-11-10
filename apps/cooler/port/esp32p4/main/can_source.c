/*
 * can_source.c - TWAI -> sevcon_tpdo -> cooler, owned by the main task.
 *
 * State, as seen from one poll to the next:
 *
 *   no link     open on the retry timer (at once the first time, then every
 *               RETRY_MS after a failure); the cooler gets nothing and goes
 *               stale after the core's boot grace / stale timeout
 *               (outputs forced ON, NO DATA).
 *   link        drain, decode, feed; bus-off -> cooler + recover steps;
 *               auto bit rate -> canrate_probe, retune on its answer; once
 *               locked, REPROBE_MS without a decoded TPDO starts it again.
 *   reopen      cob_id / can_bitrate changed in the config, or a driver call
 *               failed: close, then open again with the current config. The
 *               close fails while a bus-off recovery runs in the background;
 *               it is retried every poll and succeeds once that is over.
 *
 * The COB-ID sits in the hardware acceptance filter, which is fixed at
 * install, so a COB-ID change is a reopen. A bit rate change from the console
 * is a reopen too (one path for every config change); the auto-baud steps use
 * twai_link_set_bitrate.
 *
 * Nothing here waits: twai_link_* install/uninstall/start/stop and
 * can_link_recv / get_stats / recover all return at once (recv with a zero
 * timeout, recovery runs in the background), so the task watchdog is never at
 * risk from this file.
 */
#include "can_source.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

#include "canrate_probe.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "sevcon_tpdo.h"
#include "twai_link.h"

static const char *TAG = "can";

#define CAN_CONTROLLER   0
#define RX_QUEUE_LEN     32u
#define MAX_FRAMES_POLL  32u      /* per loop; the rest waits for the next one */
#define RETRY_MS         3000u
#define REPROBE_MS       10000u   /* auto, locked: no TPDO this long -> probe again */

static can_link_t      *s_link;
static uint32_t         s_cob;        /* the filter the link was opened with */
static uint32_t         s_cfg_rate;   /* cfg.can_bitrate at open; 0 = auto */
static uint32_t         s_rate;       /* what the controller runs at now */
static bool             s_reopen;
static bool             s_retry_armed;
static uint32_t         s_retry_at;
static bool             s_bus_off;    /* latched: first bus_off until recovery is done */
static uint32_t         s_recover_n;  /* can_link_recover calls in this bus-off */
static uint32_t         s_last_good;  /* last decoded TPDO (auto re-probe timer) */
static uint32_t         s_probe_steps; /* rate changes since the probe (re)started */
static uint32_t         s_err_base;   /* bus_errors at the previous probe feed */
static canrate_probe_t  s_probe;
static can_link_stats_t s_stats;
static char             s_label[24] = "CAN down";

static unsigned kbit(uint32_t rate) { return (unsigned)(rate / 1000u); }

static const char *rate_text(uint32_t cfg_rate, char *buf, size_t n)
{
    if (cfg_rate == 0) {
        return "auto";
    }
    snprintf(buf, n, "%u kbit/s", kbit(cfg_rate));
    return buf;
}

static void arm_retry(uint32_t now)
{
    s_retry_armed = true;
    s_retry_at = now + RETRY_MS;
}

static void set_label(void)
{
    if (s_link == NULL) {
        snprintf(s_label, sizeof s_label, "CAN down");
    } else if (s_cfg_rate == 0 && !canrate_probe_locked(&s_probe)) {
        snprintf(s_label, sizeof s_label, "CAN auto...");
    } else {
        snprintf(s_label, sizeof s_label, "CAN - 0x%03" PRIX32, s_cob);
    }
}

static void link_open(const cooler_cfg_t *cfg, uint32_t now)
{
    if (s_retry_armed && (int32_t)(now - s_retry_at) < 0) {
        return;
    }
    uint32_t rate = cfg->can_bitrate;
    if (rate == 0) {
        canrate_probe_init(&s_probe, now);
        rate = canrate_probe_rate(&s_probe);
    }
    const can_link_filter_t filter = { .id = cfg->cob_id, .mask = 0x7FFu, .ext = false };
    const twai_link_config_t lc = {
        .tx_gpio = CONFIG_COOLER_CAN_TX_GPIO,
        .rx_gpio = CONFIG_COOLER_CAN_RX_GPIO,
        .bitrate = rate,
        .listen_only = true,
        .filter = &filter,
        .controller = CAN_CONTROLLER,
        .rx_queue_len = RX_QUEUE_LEN,
        .tx_queue_len = 0,
    };
    if (!twai_link_open(&s_link, &lc)) {
        s_link = NULL;
        ESP_LOGE(TAG, "open failed (TWAI%d, %u kbit/s%s, COB-ID 0x%03" PRIX32
                 "); retry in %u s", CAN_CONTROLLER, kbit(rate),
                 cfg->can_bitrate == 0 ? " auto" : "", cfg->cob_id, RETRY_MS / 1000u);
        arm_retry(now);
        return;
    }
    s_retry_armed = false;
    s_cob = cfg->cob_id;
    s_cfg_rate = cfg->can_bitrate;
    s_rate = rate;
    s_bus_off = false;
    s_recover_n = 0;
    s_err_base = 0;
    s_last_good = now;
    s_probe_steps = 0;
    if (s_cfg_rate == 0) {
        ESP_LOGI(TAG, "opened: TWAI%d listen-only, TX GPIO%d RX GPIO%d, COB-ID 0x%03" PRIX32
                 ", auto bit rate, probing %u kbit/s", CAN_CONTROLLER,
                 CONFIG_COOLER_CAN_TX_GPIO, CONFIG_COOLER_CAN_RX_GPIO, s_cob, kbit(rate));
    } else {
        ESP_LOGI(TAG, "opened: TWAI%d listen-only, TX GPIO%d RX GPIO%d, COB-ID 0x%03" PRIX32
                 ", %u kbit/s", CAN_CONTROLLER,
                 CONFIG_COOLER_CAN_TX_GPIO, CONFIG_COOLER_CAN_RX_GPIO, s_cob, kbit(rate));
    }
}

static void link_close(void)
{
    static bool deferred_logged;   /* log the recovery wait once */
    if (!twai_link_close(s_link)) {
        if (!deferred_logged) {
            ESP_LOGW(TAG, "close deferred: bus-off recovery in progress");
            deferred_logged = true;
        }
        return;
    }
    deferred_logged = false;
    s_link = NULL;
    s_reopen = false;
    s_bus_off = false;
    s_recover_n = 0;
    ESP_LOGI(TAG, "closed");
}

/* A driver call failed: the link may be down. Close and reopen on the timer. */
static void link_failed(const char *what, uint32_t now)
{
    ESP_LOGE(TAG, "%s failed; reopening in %u s", what, RETRY_MS / 1000u);
    s_reopen = true;
    arm_retry(now);
}

static void probe_step(uint32_t good, uint32_t now)
{
    if (s_cfg_rate != 0 || s_bus_off) {
        return;
    }
    if (good > 0) {
        s_last_good = now;
    }
    if (canrate_probe_locked(&s_probe)) {
        if ((uint32_t)(now - s_last_good) < REPROBE_MS) {
            return;
        }
        /* The bus went quiet or changed rate under us: probe again, starting
         * with a fresh window on the rate we had. The steps below retune. */
        ESP_LOGW(TAG, "auto bit rate: no frames for %u s at %u kbit/s, re-probing",
                 REPROBE_MS / 1000u, kbit(s_rate));
        canrate_probe_unlock(&s_probe, now);
        s_probe_steps = 0;
        s_err_base = s_stats.bus_errors;
        s_last_good = now;
        return;
    }
    const uint32_t errs = s_stats.bus_errors >= s_err_base ? s_stats.bus_errors - s_err_base
                                                           : s_stats.bus_errors;
    s_err_base = s_stats.bus_errors;
    const uint32_t rate = canrate_probe_feed(&s_probe, good, errs, now);
    if (canrate_probe_locked(&s_probe)) {
        ESP_LOGI(TAG, "auto bit rate: locked at %u kbit/s", kbit(s_rate));
        s_last_good = now;
        return;
    }
    if (rate == s_rate) {
        return;
    }
    /* A silent bus cycles the candidates every window for as long as it
     * lasts: the steps go to DEBUG, one INFO line per full cycle. */
    ESP_LOGD(TAG, "auto bit rate: no lock at %u kbit/s, trying %u kbit/s", kbit(s_rate),
             kbit(rate));
    if (++s_probe_steps % (uint32_t)CANRATE_NUM == 0u) {
        ESP_LOGI(TAG, "auto bit rate: still probing, no frames");
    }
    if (twai_link_set_bitrate(s_link, rate)) {
        s_rate = rate;
        s_err_base = 0;   /* a fresh driver counts from zero */
        ESP_LOGD(TAG, "rate %u kbit/s", kbit(rate));
    } else {
        link_failed("set bit rate", now);
    }
}

void can_source_poll(cooler_t *cooler, const cooler_cfg_t *cfg, uint32_t now)
{
    if (s_link != NULL && !s_reopen && (cfg->cob_id != s_cob || cfg->can_bitrate != s_cfg_rate)) {
        char a[16], b[16];
        ESP_LOGI(TAG, "config changed (COB-ID 0x%03" PRIX32 " -> 0x%03" PRIX32
                 ", bit rate %s -> %s): reopening", s_cob, cfg->cob_id,
                 rate_text(s_cfg_rate, a, sizeof a), rate_text(cfg->can_bitrate, b, sizeof b));
        s_reopen = true;
        s_retry_armed = false;   /* reopen at once */
    }
    if (s_link != NULL && s_reopen) {
        link_close();
    }
    if (s_link == NULL) {
        link_open(cfg, now);
    }

    uint32_t good = 0;
    if (s_link != NULL) {
        /* The live cfg->cob_id, not s_cob: they only differ while a reopen
         * (close deferred by a bus-off recovery) is pending, and then frames
         * passing the old filter fail to decode and the cooler goes stale,
         * which is the fail-safe direction. */
        const sevcon_tpdo_cfg_t tcfg = {
            .cob_id          = cfg->cob_id,
            .temp_offset     = cfg->temp_offset,
            .heatsink_offset = cfg->heatsink_offset,
        };
        can_frame_t f;
        for (uint32_t n = 0; n < MAX_FRAMES_POLL && can_link_recv(s_link, &f); n++) {
            sevcon_sample_t smp;
            if (sevcon_tpdo_decode(&f, &tcfg, &smp)) {
                cooler_on_sample(cooler, &smp, now);
                good++;
            }
        }
        can_link_get_stats(s_link, &s_stats);
    } else {
        s_stats = (can_link_stats_t){ 0 };
    }

    /*
     * get_stats reports bus_off in BUS_OFF and in the STOPPED state recovery
     * leaves behind, but not while RECOVERING in between. Each
     * can_link_recover call made while bus_off is reported does one step:
     * odd calls initiate recovery (BUS_OFF), even calls restart the
     * controller (STOPPED). So the bus-off is over only once an even number
     * of steps has been made and bus_off has cleared; until then it stays
     * latched, the cooler keeps seeing it, and nothing is logged. A fresh
     * bus-off right after the restart is caught as an odd step again.
     */
    if (s_link != NULL && s_stats.bus_off && !s_bus_off) {
        s_bus_off = true;
        s_recover_n = 0;
        ESP_LOGW(TAG, "bus-off (tec %u rec %u); recovering", (unsigned)s_stats.tec,
                 (unsigned)s_stats.rec);
    }
    if (s_bus_off && s_link != NULL && !s_reopen) {
        if (s_stats.bus_off) {
            if (can_link_recover(s_link)) {
                s_recover_n++;
            } else {
                link_failed("bus-off recovery", now);
            }
        } else if (s_recover_n >= 2u && s_recover_n % 2u == 0u) {
            s_bus_off = false;
            s_recover_n = 0;
            s_err_base = s_stats.bus_errors;
            ESP_LOGI(TAG, "bus-off recovered");
        }
    }
    cooler_set_bus_off(cooler, s_bus_off, now);

    if (s_link != NULL && !s_reopen) {
        probe_step(good, now);
    }
    set_label();
}

void can_source_get(can_link_stats_t *stats, uint32_t *bitrate, const char **label)
{
    *stats = s_stats;
    const bool active = s_link != NULL && !s_reopen
                        && (s_cfg_rate != 0 || canrate_probe_locked(&s_probe));
    *bitrate = active ? s_rate : 0;
    *label = s_label;
}
