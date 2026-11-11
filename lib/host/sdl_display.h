/*
 * SDL backend for the host GUI simulators.
 *
 * Renders LVGL's RGB565 output into an SDL window. With px_is_paper set it is
 * a one-bit preview (what a reflective mono panel shows); without, full colour.
 */
#ifndef SDL_DISPLAY_H
#define SDL_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct {
    const char *title;
    int hor_res, ver_res;          /* LVGL display size */
    int visible_w, visible_h;      /* window / screenshot area, top-left aligned */
    int zoom;                      /* integer window zoom */
    /* Non-NULL: 1-bit mono preview using this rule. NULL: full colour. */
    bool (*px_is_paper)(uint16_t rgb565);
    /* Draw pixels outside the inscribed circle black (round panels). */
    bool round_mask;
} sim_display_cfg_t;

lv_display_t *sim_display_init(const sim_display_cfg_t *cfg);

/*
 * Pump SDL events. Returns false when the window has been closed. `n` calls
 * on_key('n'), shift-N calls on_key('N').
 */
bool sim_poll_events(void (*on_key)(char key, void *ctx), void *ctx);

/*
 * Optional: call `cb(ctx)` for every left mouse click in the window. Not set by
 * default, so simulators that never call this see no change.
 */
void sim_set_click_cb(void (*cb)(void *ctx), void *ctx);

/*
 * Optional: also deliver the keys 'd' and 't' to `cb`. They are not passed to
 * sim_poll_events' on_key, so simulators that do not register here are unchanged.
 */
void sim_set_extra_key_cb(void (*cb)(char key, void *ctx), void *ctx);

/*
 * Create an LVGL pointer indev fed from the SDL left mouse button and motion
 * (window coordinates divided by the zoom). Call after sim_display_init.
 */
lv_indev_t *sim_display_add_pointer(void);

/* Write the visible area of the current framebuffer to a binary PPM. */
bool sim_screenshot(const char *path);

void sim_deinit(void);

#endif /* SDL_DISPLAY_H */
