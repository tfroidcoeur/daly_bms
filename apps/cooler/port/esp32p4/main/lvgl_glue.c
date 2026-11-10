/*
 * lvgl_glue.c - LVGL 9.5 display and input on the ESP32-P4 board.
 *
 * Hand-rolled rather than esp_lvgl_port: the port runs LVGL in its own task
 * behind its own lock, but the cooler's loop must order "update UI from the
 * core, then lv_timer_handler" itself (see main.c), and there is a single
 * display and a single polled touch, which is ~150 lines. It also keeps
 * one fewer component whose version must line up with LVGL 9.5.
 *
 * Render mode: DIRECT, with LVGL's two draw buffers being the DPI driver's
 * two framebuffers in PSRAM (num_fbs = 2). LVGL renders only the dirty areas
 * straight into the off-screen framebuffer; nothing is ever copied, so DMA2D
 * is off. On the last area of a frame we write the touched rows back from the
 * cache and hand the buffer to the DPI driver (esp_lcd_panel_draw_bitmap with
 * a pointer inside a framebuffer = "switch to it", no copy), then wait for
 * the frame-complete interrupt: from then the DMA scans the new buffer and the
 * old one is free for LVGL. Swapping only between frames makes it tear-free.
 * The cost is one wait of at most one panel frame (~7.6 ms at ~131 Hz) and
 * LVGL's own sync copy of the previous frame's dirty areas into the new back
 * buffer (refr_sync_areas). FULL mode would redraw 1 MB per frame; PARTIAL
 * mode would need CPU/DMA2D copies into a framebuffer that is being scanned.
 *
 * Cache write-back range: this frame's dirty rows plus the previous frame's
 * (those were copied in by LVGL's sync step), as one row band. Full width,
 * since the framebuffer rows are contiguous and the driver syncs whole rows.
 */
#include "lvgl_glue.h"

#include "esp_attr.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "lvgl_glue";

/* One panel frame is ~7.6 ms; 50 ms means the DPI interrupt stopped. */
#define SWAP_TIMEOUT_MS 50

static board_t *s_board;
static SemaphoreHandle_t s_frame_sem;

static int32_t s_cur_y1 = INT32_MAX, s_cur_y2 = -1;   /* this frame's dirty rows */
static int32_t s_prev_y1 = INT32_MAX, s_prev_y2 = -1; /* last frame's */
static int64_t s_frame_flush_us;

static lvgl_glue_stats_t s_stats;

static bool s_pressed;
static int32_t s_last_x, s_last_y;
static bool s_tap;

/* ---------------------------------------------------------------- tick */

static uint32_t tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---------------------------------------------------------------- display */

static IRAM_ATTR bool on_frame_done(void *user_ctx)
{
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_frame_sem, &woken);
    return woken == pdTRUE;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    const int64_t t0 = esp_timer_get_time();

    if (area->y1 < s_cur_y1) {
        s_cur_y1 = area->y1;
    }
    if (area->y2 > s_cur_y2) {
        s_cur_y2 = area->y2;
    }

    if (lv_display_flush_is_last(disp)) {
        const int32_t y1 = s_cur_y1 < s_prev_y1 ? s_cur_y1 : s_prev_y1;
        const int32_t y2 = s_cur_y2 > s_prev_y2 ? s_cur_y2 : s_prev_y2;

        /* px_map is the framebuffer base in DIRECT mode: write back rows
         * y1..y2 and make it the buffer the DMA picks at the next frame. */
        esp_lcd_panel_draw_bitmap(s_board->panel, 0, (int)y1, BOARD_LCD_H_RES, (int)y2 + 1, px_map);

        /* A frame-complete that arrived before the switch says nothing about
         * the new buffer: drop it, then wait for the next one.
         *
         * Race: the DPI ISR may run on the other core between draw_bitmap and
         * this drain. If it fired after the switch took effect, the drain
         * eats that one and we wait one more frame (~7.6 ms) needlessly. If
         * it fired just before the DMA latched the new index, the drain
         * cannot tell, and the Take below may return on that stale give, so
         * LVGL may start drawing into the buffer that is still scanned for
         * one frame: at worst one frame of tearing. Neither case can hang;
         * the Take below is bounded by SWAP_TIMEOUT_MS. */
        xSemaphoreTake(s_frame_sem, 0);
        if (xSemaphoreTake(s_frame_sem, pdMS_TO_TICKS(SWAP_TIMEOUT_MS)) != pdTRUE) {
            s_stats.swap_timeouts++;
        }

        s_prev_y1 = s_cur_y1;
        s_prev_y2 = s_cur_y2;
        s_cur_y1 = INT32_MAX;
        s_cur_y2 = -1;

        s_frame_flush_us += esp_timer_get_time() - t0;
        const uint32_t us = (uint32_t)s_frame_flush_us;
        s_stats.frames++;
        s_stats.flush_us_sum += us;
        if (us > s_stats.flush_us_max) {
            s_stats.flush_us_max = us;
        }
        s_frame_flush_us = 0;
    } else {
        s_frame_flush_us += esp_timer_get_time() - t0;
    }
    lv_display_flush_ready(disp);
}

/* ---------------------------------------------------------------- touch */

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    esp_lcd_touch_point_data_t pt[1];
    uint8_t n = 0;

    /* An I2C error says nothing about the finger: report the last known
     * state, so an error mid-press is not a release (= a phantom tap that
     * could ack an alarm). */
    if (esp_lcd_touch_read_data(s_board->touch) != ESP_OK) {
        data->point.x = s_last_x;
        data->point.y = s_last_y;
        data->state = s_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        return;
    }
    esp_lcd_touch_get_data(s_board->touch, pt, &n, 1);
    if (n > 0) {
        s_last_x = (int32_t)pt[0].x;
        s_last_y = (int32_t)pt[0].y;
        data->point.x = s_last_x;
        data->point.y = s_last_y;
        data->state = LV_INDEV_STATE_PRESSED;
        s_pressed = true;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
        if (s_pressed) {
            s_tap = true;   /* press then release = one tap */
        }
        s_pressed = false;
    }
}

bool lvgl_glue_take_tap(void)
{
    const bool t = s_tap;
    s_tap = false;
    return t;
}

void lvgl_glue_take_stats(lvgl_glue_stats_t *out)
{
    *out = s_stats;
    s_stats = (lvgl_glue_stats_t){ 0 };
}

/* ---------------------------------------------------------------- init */

lv_display_t *lvgl_glue_init(board_t *b)
{
    s_board = b;
    s_frame_sem = xSemaphoreCreateBinary();
    configASSERT(s_frame_sem);

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = lv_display_create(BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    configASSERT(disp);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    /* buf_1 = fb[1]: the DMA scans fb[0] after init, so the first render goes
     * off-screen. */
    const uint32_t fb_bytes = BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2;
    lv_display_set_buffers(disp, b->fb[1], b->fb[0], fb_bytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(disp, flush_cb);
    /* Not fatal: without it every flush waits SWAP_TIMEOUT_MS (counted as
     * swap timeouts in the perf log), and the cooler keeps running. */
    if (board_set_frame_done_cb(b, on_frame_done, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "frame-done callback not registered; flushes will time out");
    }

    if (b->touch) {
        lv_indev_t *indev = lv_indev_create();
        lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev, touch_read_cb);
        lv_indev_set_display(indev, disp);
    }
    ESP_LOGI(TAG, "LVGL %d.%d.%d, direct mode on 2 DPI framebuffers, touch %s",
             LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
             b->touch ? "on" : "off");
    return disp;
}
