/*
 * board.h - Waveshare ESP32-P4-WIFI6-Touch-LCD-4C: display, touch, backlight.
 *
 * Board bring-up only. Knows nothing about the cooler or LVGL; the pins come
 * from Kconfig (main/Kconfig.projbuild), the facts from
 * docs/cooler/hardware/esp32-p4-lcd-4c.md.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"

#define BOARD_LCD_H_RES 720
#define BOARD_LCD_V_RES 720

typedef struct {
    esp_lcd_panel_handle_t panel; /* JD9365 over MIPI-DSI, DPI video mode */
    void *fb[2];                  /* the two DPI framebuffers, RGB565, PSRAM */
    esp_lcd_touch_handle_t touch; /* GT911; NULL if it did not answer */
} board_t;

/*
 * Put the backlight pin under LEDC at duty 0 (dark). The pin is LOW = bright
 * and is low/floating from reset, so call this first thing in app_main.
 * Idempotent: board_init calls it too and a second call changes nothing.
 */
esp_err_t board_backlight_init(void);

/* Backlight (off), DSI PHY power, DSI bus, JD9365, touch. The panel scans
 * fb[0] after this. Touch failure is logged and leaves b->touch NULL; display
 * failure is returned. */
esp_err_t board_init(board_t *b);

/* 0..100; clamped. Does nothing before board_backlight_init. */
void board_backlight_set(int pct);

/* Called from the DPI driver's ISR each time a frame has been scanned out,
 * i.e. at the point where a newly selected framebuffer takes effect. */
typedef bool (*board_frame_done_cb_t)(void *user_ctx);
esp_err_t board_set_frame_done_cb(board_t *b, board_frame_done_cb_t cb, void *user_ctx);
