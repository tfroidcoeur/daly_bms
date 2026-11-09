/*
 * The parts of the cooler UI, one .c file each. Each create function adds its
 * objects to `parent` (the whole screen, sized from the display resolution) and
 * is called once, in z-order, by ui_cooler_init. Each update function reads the
 * model only and must be cheap when nothing changed.
 */
#ifndef UI_PARTS_H
#define UI_PARTS_H

#include <stdbool.h>

#include "ui_cooler.h"

/* gauge.c */
void gauge_create(lv_obj_t *parent, const cooler_cfg_t *cfg);
void gauge_update(const ui_model_t *m);

/* status_row.c */
void status_row_create(lv_obj_t *parent);
void status_row_update(const ui_model_t *m);

/* page_detail.c: covers the gauge and status row; hidden until _show(true). */
void page_detail_create(lv_obj_t *parent);
void page_detail_show(bool on);
void page_detail_update(const ui_model_t *m);   /* may be called while hidden */

/* alarm_ui.c: topmost layer, hidden while the alarm kind is ALARM_NONE. */
void alarm_ui_create(lv_obj_t *parent);
void alarm_ui_update(const ui_model_t *m);

#endif /* UI_PARTS_H */
