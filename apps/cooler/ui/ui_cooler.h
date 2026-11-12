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
    bool                   outputs_unknown; /* dash link down: pump/fan state in st is not current */
} ui_model_t;

typedef enum { UI_TAP_NONE, UI_TAP_ACK, UI_TAP_DETAIL } ui_tap_t;

/* One cooler UI: gauge, status row, detail page and alarm overlay. Opaque here,
 * defined in ui_parts.h. */
typedef struct cooler_ui cooler_ui_t;

/*
 * Build an instance filling `parent`. Geometry comes from the parent's content
 * size (lv_obj_get_content_width/height), never from the display, so call this
 * once the parent has its final size. It styles the parent itself: the face
 * background colour, opaque, and not scrollable. side_label ("L", "R") is shown in the
 * status row; NULL shows none. Returns NULL when out of memory. Never freed.
 */
cooler_ui_t *ui_cooler_create(lv_obj_t *parent, const cooler_cfg_t *cfg,
                              const char *side_label);
/* Call every loop; cheap when nothing changed. */
void        ui_cooler_update(cooler_ui_t *ui, const ui_model_t *m);
/*
 * A tap: if an alarm is showing and not acked -> returns UI_TAP_ACK (the caller
 * calls alarm_state_ack); otherwise toggles the detail page and returns UI_TAP_DETAIL.
 */
ui_tap_t    ui_cooler_tap(cooler_ui_t *ui, const ui_model_t *m);
bool        ui_cooler_detail_shown(const cooler_ui_t *ui);
/* Show or hide the detail page directly, for a caller that owns the flag. */
void        ui_cooler_show_detail(cooler_ui_t *ui, bool on);
/* The big number's current text ("63", "--"), for tests. */
const char *ui_cooler_value_text(const cooler_ui_t *ui);

/*
 * The breathing of the HOT halo, for anything else that should pulse in step
 * with it: drive a timer every UI_BREATH_TICK_MS and scale by
 * ui_breath_level(lv_tick_get()), which runs 0 .. LV_TRIGO_SIN_MAX and back
 * over UI_BREATH_PERIOD_MS, starting dark.
 */
#define UI_BREATH_PERIOD_MS 2000u
#define UI_BREATH_TICK_MS   125u
int32_t ui_breath_level(uint32_t tick_ms);

#endif /* UI_COOLER_H */
