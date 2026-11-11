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

#endif /* BMS_CENTRE_H */
