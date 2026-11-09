/*
 * Cooler UI: public interface. The parts behind it (gauge, status row, detail
 * page, alarm overlay) are private, see ui_parts.h.
 *
 * Platform-free apart from LVGL: the caller owns all state and hands the UI a
 * read-only snapshot (ui_model_t) on every loop. Nothing here touches the
 * cooler, the alarm state or the CAN link.
 */
#ifndef UI_COOLER_H
#define UI_COOLER_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "cooler.h"
#include "alarm_state.h"
#include "can_link.h"

/* Snapshot passed to ui_cooler_update()/ui_cooler_tap(). All pointers are
 * read-only and only need to stay valid for the duration of the call; the UI
 * keeps no reference to them afterwards. */
typedef struct {
    const cooler_cfg_t    *cfg;
    const cooler_status_t *st;
    const alarm_state_t   *alarm;
    can_link_stats_t       can;          /* counters for the detail page */
    uint32_t               bitrate;      /* active bit rate, 0 = not locked / n.a. */
    const char            *src_label;    /* e.g. "vcan0 - 0x281" */
    uint32_t               now_ms;
} ui_model_t;

typedef enum { UI_TAP_NONE, UI_TAP_ACK, UI_TAP_DETAIL } ui_tap_t;

/* Geometry from lv_display_get_horizontal/vertical_resolution, never hard-coded 720. */
void     ui_cooler_init(lv_obj_t *screen, const cooler_cfg_t *cfg);
/* Call every loop; cheap when nothing changed. */
void     ui_cooler_update(const ui_model_t *m);
/*
 * A tap: if an alarm is showing and not acked -> returns UI_TAP_ACK (the caller
 * calls alarm_state_ack); otherwise toggles the detail page and returns UI_TAP_DETAIL.
 */
ui_tap_t ui_cooler_tap(const ui_model_t *m);
bool     ui_cooler_detail_shown(void);

#endif /* UI_COOLER_H */
