/*
 * Cooler monitor on the Waveshare ESP32-P4-WIFI6-Touch-LCD-4C.
 *
 * Sevcon TPDO2 over listen-only TWAI (can_source.c) -> cooler core -> pump and
 * fan GPIOs, plus the cooler UI on the display. CONFIG_COOLER_FAKE_DATA swaps
 * CAN for a synthetic cycle (fake_source.c); the outputs are driven either way.
 *
 * The outputs are driven OFF before anything else runs; from then on the loop
 * drives them every iteration from the core's status and decides nothing
 * itself. No init failure (NVS, display, touch, CAN) stops that loop, so the
 * core's boot-grace and stale rules still force them ON when no data comes.
 *
 * One task (app_main) owns LVGL. The console task (cooler_console) shares the
 * cooler, the alarm state and the config with it, so every core call and
 * every read of the config here is made holding `g_lock`.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "alarm_state.h"
#include "backlight_policy.h"
#include "board.h"
#include "can_source.h"
#include "cooler.h"
#include "cooler_console.h"
#include "cooler_settings.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "fake_source.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "lvgl_glue.h"
#include "esp32kit/nvs_kv.h"
#include "sdkconfig.h"
#include "ui_cooler.h"

static const char *TAG = "cooler";

#define LOOP_MIN_MS 5u
#define LOOP_MAX_MS 33u
#define PERF_PERIOD_MS 5000u
#define FAKE_NAG_MS 60000u

static cooler_cfg_t     g_cfg;
static cooler_t         g_cooler;
static alarm_state_t    g_alarm;
static cooler_status_t  g_st;
static ui_model_t       g_model;
static cooler_ui_t     *g_ui;
static cooler_cmd_ctx_t g_ctx;
static SemaphoreHandle_t g_lock;
static board_t          g_board;

static uint32_t now_ms(void *user)
{
    (void)user;
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void build_model(uint32_t now)
{
    g_model.cfg       = &g_cfg;
    g_model.st        = &g_st;
    g_model.alarm     = &g_alarm;
#if CONFIG_COOLER_FAKE_DATA
    g_model.can       = (can_link_stats_t){ 0 };
    g_model.bitrate   = 0;
    g_model.src_label = "fake";
#else
    can_source_get(&g_model.can, &g_model.bitrate, &g_model.src_label);
#endif
    g_model.now_ms    = now;
}

/* ------------------------------------------------- change log (as the sim) */

static const char *src_name(cooler_src_t s)
{
    switch (s) {
    case SRC_OK:          return "OK";
    case SRC_WAITING:     return "WAITING";
    case SRC_STALE:       return "STALE";
    case SRC_FAULT:       return "SENSOR FAULT";
    case SRC_BUS_OFF:     return "BUS OFF";
    case SRC_CFG_INVALID: return "CFG INVALID";
    }
    return "?";
}

static void log_output(const char *name, bool on, bool is_pump)
{
    const cooler_status_t *st = &g_st;
    const cooler_ovr_t ovr = is_pump ? st->pump_ovr : st->fan_ovr;
    const int16_t t_on  = is_pump ? g_cfg.pump_on : g_cfg.fan_on;
    const int16_t t_off = is_pump ? g_cfg.pump_off : g_cfg.fan_off;
    char why[64];

    /* "forced" only for an ON the core imposed (source not OK, the recovery
     * hold-off, TOO HOT) that a manual ON did not ask for anyway; it is
     * checked first so a manual OFF cannot hide it. An OFF is never forced.
     * "manual" only when the output is what the override asks for. */
    const bool forced = on && ovr != OVR_ON
                        && (st->src != SRC_OK || g_cooler.recovering
                            || st->band == BAND_TOO_HOT);
    if (forced && st->src != SRC_OK) {
        const alarm_kind_t k = alarm_state_kind(&g_alarm);
        snprintf(why, sizeof why, "forced: %s",
                 k != ALARM_NONE ? alarm_kind_text(k) : src_name(st->src));
    } else if (forced && g_cooler.recovering) {
        snprintf(why, sizeof why, "forced: recovery hold-off");
    } else if (forced) {
        snprintf(why, sizeof why, "forced: TOO HOT");
    } else if (ovr != OVR_AUTO && on == (ovr == OVR_ON)) {
        snprintf(why, sizeof why, "manual");
    } else if (st->src != SRC_OK) {
        snprintf(why, sizeof why, "%s", st->in_grace ? "boot grace" : src_name(st->src));
    } else if (on) {
        snprintf(why, sizeof why, "%d C >= %d", (int)st->motor_c, (int)t_on);
    } else {
        snprintf(why, sizeof why, "%d C <= %d", (int)st->motor_c, (int)t_off);
    }
    ESP_LOGI(TAG, "%s %-3s (%s)", name, on ? "ON" : "OFF", why);
}

/* Call with g_lock held, after alarm_state_update. */
static void log_changes(void)
{
    /* Baseline is OFF, the level board_outputs_init leaves, so the first
     * ON (data or stale) is logged too. */
    static bool pump = false, fan = false;
    static alarm_kind_t kind = ALARM_NONE;

    if (g_st.pump_on != pump) {
        pump = g_st.pump_on;
        log_output("PUMP", pump, true);
    }
    if (g_st.fan_on != fan) {
        fan = g_st.fan_on;
        log_output("FAN ", fan, false);
    }
    const alarm_kind_t k = alarm_state_kind(&g_alarm);
    if (k != kind) {
        kind = k;
        if (k == ALARM_NONE) {
            ESP_LOGI(TAG, "ALARM cleared");
        } else {
            ESP_LOGI(TAG, "ALARM %s", alarm_kind_text(k));
        }
    }
}

static size_t free_internal(void) { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
static size_t free_psram(void) { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }

#if CONFIG_COOLER_PERF_LOG
typedef struct {
    uint32_t t0;
    uint32_t loops;
    uint64_t handler_us_sum;
    uint32_t handler_us_max;
} perf_t;

static void perf_add(perf_t *p, uint32_t handler_us, uint32_t now)
{
    p->loops++;
    p->handler_us_sum += handler_us;
    if (handler_us > p->handler_us_max) {
        p->handler_us_max = handler_us;
    }
    const uint32_t dt = now - p->t0;
    if (dt < PERF_PERIOD_MS) {
        return;
    }
    lvgl_glue_stats_t fs;
    lvgl_glue_take_stats(&fs);
    const uint32_t fps10 = fs.frames * 10000u / dt;
    ESP_LOGI(TAG, "perf: %" PRIu32 ".%" PRIu32 " fps, lv_timer_handler avg %" PRIu32
             " max %" PRIu32 " us, flush avg %" PRIu32 " max %" PRIu32 " us%s, "
             "free internal %u, PSRAM %u",
             fps10 / 10u, fps10 % 10u,
             (uint32_t)(p->handler_us_sum / p->loops), p->handler_us_max,
             fs.frames ? fs.flush_us_sum / fs.frames : 0u, fs.flush_us_max,
             fs.swap_timeouts ? " (SWAP TIMEOUTS)" : "",
             (unsigned)free_internal(), (unsigned)free_psram());
    *p = (perf_t){ .t0 = now };
}
#endif

/* Call with g_lock held: the effective outputs as the core decided them. */
static void drive_outputs(void)
{
    board_output_set(BOARD_OUT_PUMP, g_st.pump_on);
    board_output_set(BOARD_OUT_FAN, g_st.fan_on);
}

void app_main(void)
{
    /* Pump and fan start OFF (the level is latched before the pin becomes an
     * output, so it never pulses ON). The core decides from here on: during
     * the boot grace before the first frame it keeps them OFF, then forces
     * them ON on stale. */
    if (board_outputs_init() != ESP_OK) {
        ESP_LOGE(TAG, "output init failed");
    }
    /* The backlight pin is LOW = bright and sits low/floating from reset:
     * put it under LEDC at duty 0 (dark) next. */
    if (board_backlight_init() != ESP_OK) {
        ESP_LOGE(TAG, "backlight init failed");
    }

    /* nvs_kv_init() starts over a partition from another firmware rather
     * than run without settings. */
    const esp_err_t nvs_err = nvs_kv_init();
    if (nvs_err != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s); using build defaults",
                 esp_err_to_name(nvs_err));
    }
    cooler_settings_load(&g_cfg);
    const uint32_t t0 = now_ms(NULL);
    cooler_init(&g_cooler, &g_cfg, t0);
    alarm_state_init(&g_alarm, &g_cfg);
#if CONFIG_COOLER_FAKE_DATA
    fake_source_init(t0);
    ESP_LOGW(TAG, "*** FAKE DATA: CAN is not opened; the cooler and the pump/fan outputs "
             "follow a synthetic 60 s cycle (CONFIG_COOLER_FAKE_DATA) ***");
#else
    ESP_LOGI(TAG, "source: CAN (listen-only TWAI, see the \"can\" log lines)");
#endif

    g_lock = xSemaphoreCreateMutex();
    configASSERT(g_lock);
    g_ctx.cfg = &g_cfg;
    g_ctx.cooler = &g_cooler;
    g_ctx.persist = cooler_settings_save;
    g_ctx.now_ms = now_ms;
    cooler_console_start(&g_ctx, g_lock);

    /* A display failure must not stop the cooler, which drives the pump and
     * fan: log it and run headless. */
    const bool display = board_init(&g_board) == ESP_OK;
    if (display) {
        lvgl_glue_init(&g_board);

        /* The gauge's ~518 KB A8 face tint is a single lv_malloc, which goes
         * to PSRAM (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL); the delta shows it. */
        const size_t int0 = free_internal(), ps0 = free_psram();
        xSemaphoreTake(g_lock, portMAX_DELAY);
        g_ui = ui_cooler_create(lv_screen_active(), &g_cfg, NULL);
        configASSERT(g_ui);
        cooler_get_status(&g_cooler, t0, &g_st);
        build_model(t0);
        ui_cooler_update(g_ui, &g_model);
        xSemaphoreGive(g_lock);
        ESP_LOGI(TAG, "ui_cooler_create: internal %u -> %u (-%d), PSRAM %u -> %u (-%d)",
                 (unsigned)int0, (unsigned)free_internal(), (int)(int0 - free_internal()),
                 (unsigned)ps0, (unsigned)free_psram(), (int)(ps0 - free_psram()));

        /* First frame into the framebuffer, then light up: no garbage flash. */
        lv_refr_now(NULL);
        board_backlight_set(CONFIG_COOLER_BACKLIGHT_PCT);
    } else {
        ESP_LOGE(TAG, "display init failed; running without UI");
    }

    /* From here a hung loop trips the task watchdog, which panics and reboots
     * (CONFIG_ESP_TASK_WDT_PANIC, panic = print + reboot): the pins go OFF
     * through ROM boot and the core's grace / stale rules take over again.
     * A failed subscribe only loses that, so it is logged, not fatal. */
    if (esp_task_wdt_add(NULL) != ESP_OK) {
        ESP_LOGE(TAG, "task watchdog subscribe failed; running unwatched");
    }
#if CONFIG_COOLER_PERF_LOG
    perf_t perf = { .t0 = now_ms(NULL) };
#endif
#if CONFIG_COOLER_FAKE_DATA
    uint32_t fake_nag = now_ms(NULL);
#endif
    const backlight_cfg_t bl_cfg = {
        .dim_after_ms = (uint32_t)CONFIG_COOLER_BACKLIGHT_DIM_MIN * 60000u,
        .normal_pct   = CONFIG_COOLER_BACKLIGHT_PCT,
        .dim_pct      = CONFIG_COOLER_BACKLIGHT_DIM_PCT,
    };
    backlight_state_t bl;
    int bl_pct = CONFIG_COOLER_BACKLIGHT_PCT;
    {
        const backlight_in_t in0 = {
            .alarm = false, .touched = false,
            .band = g_st.band, .pump_on = g_st.pump_on, .fan_on = g_st.fan_on,
        };
        backlight_state_init(&bl, &in0, now_ms(NULL));
    }

    for (;;) {
        const uint32_t now = now_ms(NULL);

        xSemaphoreTake(g_lock, portMAX_DELAY);
#if CONFIG_COOLER_FAKE_DATA
        fake_source_poll(&g_cooler, now);
        if (now - fake_nag >= FAKE_NAG_MS) {
            fake_nag = now;
            ESP_LOGW(TAG, "FAKE DATA: CAN is not in use");
        }
#else
        /* Never blocks; reads the config here, so a console cfg set of
         * cob_id / can_bitrate is picked up on this pass. */
        can_source_poll(&g_cooler, &g_cfg, now);
#endif
        cooler_tick(&g_cooler, now);
        cooler_get_status(&g_cooler, now, &g_st);
        drive_outputs();
        alarm_state_update(&g_alarm, &g_st, now);
        log_changes();
        build_model(now);
        /*
         * The UI is updated from the fresh snapshot *before* lv_timer_handler,
         * so the frame rendered below already shows this loop's state (no
         * extra loop of latency), and all widget changes of one loop are
         * coalesced into a single refresh. The tap was detected by the last
         * lv_timer_handler (the indev read) and is acted on here, under the
         * lock, because acking touches the alarm state.
         */
        if (display) {
            const bool tap = lvgl_glue_take_tap();
            /* A tap on a dimmed screen only wakes it (backlight_policy
             * below); it is not also a page change or an ack. */
            const bool dimmed = bl_pct < bl_cfg.normal_pct;
            if (tap && !dimmed && ui_cooler_tap(g_ui, &g_model) == UI_TAP_ACK) {
                alarm_state_ack(&g_alarm, now);
            }
            ui_cooler_update(g_ui, &g_model);

            const backlight_in_t in = {
                .alarm   = alarm_state_kind(&g_alarm) != ALARM_NONE,
                .touched = tap,
                .band    = g_st.band,
                .pump_on = g_st.pump_on,
                .fan_on  = g_st.fan_on,
            };
            const int pct = backlight_policy(&bl_cfg, &bl, &in, now, &bl);
            if (pct != bl_pct) {
                bl_pct = pct;
                board_backlight_set(pct);
            }
        }
        xSemaphoreGive(g_lock);

        uint32_t wait_ms = LOOP_MAX_MS;
        if (display) {
            const int64_t h0 = esp_timer_get_time();
            wait_ms = lv_timer_handler();
            const uint32_t handler_us = (uint32_t)(esp_timer_get_time() - h0);
#if CONFIG_COOLER_PERF_LOG
            perf_add(&perf, handler_us, now_ms(NULL));
#else
            (void)handler_us;
#endif
        }
        if (wait_ms < LOOP_MIN_MS) {
            wait_ms = LOOP_MIN_MS;
        } else if (wait_ms > LOOP_MAX_MS) {
            wait_ms = LOOP_MAX_MS;
        }
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
}
