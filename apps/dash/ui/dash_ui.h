/*
 * The CM5 dashboard screen: the left cooling gauge, the BMS centre column drawn
 * inside an upright battery, and the right cooling gauge.
 *
 * Three full-height zone objects come from dash_layout. Each side zone is the
 * parent of one cooler UI instance; the centre zone is the battery's parent.
 * Touches go to the zones (every descendant bubbles its events up) and come out
 * as dash_input_t through the on_input callback; the caller feeds them to
 * dash_input. The UI only reads dash_state_t.
 *
 * One dashboard per process: the state is static.
 */
#ifndef DASH_UI_H
#define DASH_UI_H

#include <stdint.h>

#include "lvgl.h"
#include "dash_state.h"

/* Long-press time of the pointer, for the centre's detail view. */
#define DASH_LONG_PRESS_MS 600

typedef enum { DASH_ZONE_LEFT, DASH_ZONE_CENTRE, DASH_ZONE_RIGHT, DASH_ZONE_COUNT } dash_zone_t;

/*
 * Build the screen. Sizes come from the screen's resolution. Every pointer
 * input device that exists at this point gets DASH_LONG_PRESS_MS, so create the
 * indev first. `d` must stay valid; `on_input` may be NULL.
 */
void dash_ui_create(lv_obj_t *screen, dash_state_t *d,
                    void (*on_input)(dash_input_t in, void *ctx), void *ctx);
/* Call every loop, after dash_tick; cheap when nothing changed. */
void dash_ui_update(const dash_state_t *d, uint32_t now_ms);

/* For tests: the centre title ("BANK", "PACK 1" ...) and the zone objects. */
const char *dash_ui_centre_title(void);
lv_obj_t   *dash_ui_zone(dash_zone_t z);

#endif /* DASH_UI_H */
