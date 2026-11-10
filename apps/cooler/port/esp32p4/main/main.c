/*
 * Cooler monitor on the Waveshare ESP32-P4-WIFI6-Touch-LCD-4C (T9a bring-up).
 *
 * Display, touch, backlight and the cooler UI, fed by fake samples
 * (CONFIG_COOLER_FAKE_DATA). No CAN and no pump/fan outputs yet (T9b).
 *
 * One task (app_main) owns LVGL. The console task (cooler_console) shares the
 * cooler, the alarm state and the config with it, so every core call and
 * every read of the config here is made holding `g_lock`.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "alarm_state.h"
#include "board.h"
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
#include "nvs_kv.h"
#include "sdkconfig.h"
#include "ui_cooler.h"

static const char *TAG = "cooler";

#define LOOP_MIN_MS 5u
#define LOOP_MAX_MS 33u
#define PERF_PERIOD_MS 5000u

static cooler_cfg_t     g_cfg;
static cooler_t         g_cooler;
static alarm_state_t    g_alarm;
static cooler_status_t  g_st;
static ui_model_t       g_model;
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
    g_model.can       = (can_link_stats_t){ 0 };
    g_model.bitrate   = 0;
#if CONFIG_COOLER_FAKE_DATA
    g_model.src_label = "fake";
#else
    g_model.src_label = "no source";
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

    if (ovr != OVR_AUTO) {
        snprintf(why, sizeof why, "manual");
    } else if (st->src != SRC_OK || st->band == BAND_TOO_HOT) {
        const alarm_kind_t k = alarm_state_kind(&g_alarm);
        snprintf(why, sizeof why, "forced: %s",
                 k != ALARM_NONE ? alarm_kind_text(k)
                 : st->src != SRC_OK ? src_name(st->src) : "TOO HOT");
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
    /* Baseline is OFF, so the boot-time fail-safe forced ON is logged too. */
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

void app_main(void)
{
    /* The backlight pin is LOW = bright and sits low/floating from reset:
     * put it under LEDC at duty 0 (dark) before anything else. */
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
#endif

    g_lock = xSemaphoreCreateMutex();
    configASSERT(g_lock);
    g_ctx.cfg = &g_cfg;
    g_ctx.cooler = &g_cooler;
    g_ctx.persist = cooler_settings_save;
    g_ctx.now_ms = now_ms;
    cooler_console_start(&g_ctx, g_lock);

    /* A display failure must not stop the cooler (it will drive the pump and
     * fan in T9b): log it and run headless. */
    const bool display = board_init(&g_board) == ESP_OK;
    if (display) {
        lvgl_glue_init(&g_board);

        /* The gauge's ~518 KB A8 face tint is a single lv_malloc, which goes
         * to PSRAM (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL); the delta shows it. */
        const size_t int0 = free_internal(), ps0 = free_psram();
        xSemaphoreTake(g_lock, portMAX_DELAY);
        ui_cooler_init(lv_screen_active(), &g_cfg);
        cooler_get_status(&g_cooler, t0, &g_st);
        build_model(t0);
        ui_cooler_update(&g_model);
        xSemaphoreGive(g_lock);
        ESP_LOGI(TAG, "ui_cooler_init: internal %u -> %u (-%d), PSRAM %u -> %u (-%d)",
                 (unsigned)int0, (unsigned)free_internal(), (int)(int0 - free_internal()),
                 (unsigned)ps0, (unsigned)free_psram(), (int)(ps0 - free_psram()));

        /* First frame into the framebuffer, then light up: no garbage flash. */
        lv_refr_now(NULL);
        board_backlight_set(CONFIG_COOLER_BACKLIGHT_PCT);
    } else {
        ESP_LOGE(TAG, "display init failed; running without UI");
    }

    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
#if CONFIG_COOLER_PERF_LOG
    perf_t perf = { .t0 = now_ms(NULL) };
#endif

    for (;;) {
        const uint32_t now = now_ms(NULL);

        xSemaphoreTake(g_lock, portMAX_DELAY);
#if CONFIG_COOLER_FAKE_DATA
        fake_source_poll(&g_cooler, now);
#endif
        cooler_tick(&g_cooler, now);
        cooler_get_status(&g_cooler, now, &g_st);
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
            if (lvgl_glue_take_tap() && ui_cooler_tap(&g_model) == UI_TAP_ACK) {
                alarm_state_ack(&g_alarm, now);
            }
            ui_cooler_update(&g_model);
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
