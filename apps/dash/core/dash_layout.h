/* Screen layout of the CM5 dashboard: gauge, BMS column, gauge. No LVGL types. */
#ifndef DASH_LAYOUT_H
#define DASH_LAYOUT_H

#include <stdint.h>

#define DASH_CENTRE_MIN_W 320

typedef struct { int32_t x, y, w, h; } dash_rect_t;
typedef struct { dash_rect_t left, centre, right; } dash_layout_t;

/* Gauge side is min(h, w * 3 / 8), flush with the left and right edges; the centre
 * takes the rest. A centre under DASH_CENTRE_MIN_W makes the gauges shrink to fit. */
dash_layout_t dash_layout(int32_t w, int32_t h);

#endif
