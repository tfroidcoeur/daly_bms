/*
 * Shared main loop of the dashboard ports. One instance per process.
 *
 *     dash_loop_init(paths, now);          paths[]: NULL leaves that link down
 *     ... create display, indev, dash_ui_create(.., dash_loop_state(), ..)
 *     every pass: dash_loop_step(now); lv_timer_handler();
 *     dash_loop_close();
 *
 * `now` is a millisecond clock, the same one LVGL's tick uses.
 */
#ifndef DASH_LOOP_H
#define DASH_LOOP_H

#include <stdint.h>

#include "dash_state.h"

void          dash_loop_init(const char *const paths[DASH_LINK_COUNT], uint32_t now);
dash_state_t *dash_loop_state(void);
/* Links in, console, dash_tick, screen update, heartbeat out. */
void          dash_loop_step(uint32_t now);
void          dash_loop_close(void);

#endif /* DASH_LOOP_H */
