/*
 * lvgl_glue.h - LVGL on the board's DPI framebuffers and GT911.
 *
 * Single-threaded: every LVGL call (including lv_timer_handler) must come from
 * the task that called lvgl_glue_init.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "board.h"
#include "lvgl.h"

/* lv_init, tick, display on b->fb[0..1], pointer indev on b->touch (if any). */
lv_display_t *lvgl_glue_init(board_t *b);

/* True once per completed touch (press then release); clears the flag. */
bool lvgl_glue_take_tap(void);

/* Frames pushed to the panel since the last call, and the time spent in the
 * flush callback per frame (cache write-back + wait for the buffer swap).
 * Resets the counters. */
typedef struct {
    uint32_t frames;
    uint32_t flush_us_sum;
    uint32_t flush_us_max;
    uint32_t swap_timeouts;
} lvgl_glue_stats_t;
void lvgl_glue_take_stats(lvgl_glue_stats_t *out);
