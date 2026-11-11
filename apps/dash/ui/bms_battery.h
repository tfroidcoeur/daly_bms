/*
 * An upright battery drawn in the cooler's neon theme: a rounded body with a
 * thick outline, a terminal cap centred on top, and a translucent fill that
 * rises from the bottom to the state of charge. While charging, the top edge
 * of the fill breathes with the gauges' HOT halo (ui_breath_level).
 *
 * Offline, the outline goes dim and dashed, the fill empties and the body shows
 * a message ("OFFLINE" unless set otherwise). The body is where the caller puts
 * its content; that content should hide itself while offline.
 */
#ifndef BMS_BATTERY_H
#define BMS_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct bms_battery bms_battery_t;

/* Fills `parent`'s content area, with margins. Call once the parent has its
 * final size. NULL when out of memory. Never freed. */
bms_battery_t *bms_battery_create(lv_obj_t *parent);
/* soc_x10: 0 .. 1000, clamped. online false: empty, dim, dashed, message. */
void bms_battery_set_soc(bms_battery_t *b, int soc_x10, bool charging, bool online);
/* The text shown while offline; copied. NULL restores "OFFLINE". */
void bms_battery_set_message(bms_battery_t *b, const char *txt);
/* The content area inside the outline. */
lv_obj_t *bms_battery_body(bms_battery_t *b);
/* Fill height in pixels, for tests. */
int32_t bms_battery_fill_px(const bms_battery_t *b);

#endif /* BMS_BATTERY_H */
