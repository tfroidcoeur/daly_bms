/*
 * The BMS centre column of the dashboard, drawn inside a bms_battery: the bank
 * or one pack (dash_state_t view), and on a long press the cell detail of a
 * pack or the three packs of the bank. Private to dash_ui.
 */
#ifndef BMS_CENTRE_H
#define BMS_CENTRE_H

#include <stdint.h>

#include "lvgl.h"
#include "dash_state.h"

typedef struct bms_centre bms_centre_t;

/* Fills `parent` with a battery. NULL when out of memory. Never freed. */
bms_centre_t *bms_centre_create(lv_obj_t *parent);
void          bms_centre_update(bms_centre_t *c, const dash_state_t *d, uint32_t now_ms);
const char   *bms_centre_title(const bms_centre_t *c);

/* The pack detail's cell plot, and the full-height track of bar `i` of `n` (n >= 1) in it. */
lv_obj_t *bms_centre_plot(const bms_centre_t *c);
void      bms_centre_cell_bar(const lv_area_t *plot, int n, int i, lv_area_t *bar);

#endif /* BMS_CENTRE_H */
