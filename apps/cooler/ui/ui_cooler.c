#include "ui_cooler.h"

#include "ui_parts.h"

static bool g_detail;

void ui_cooler_init(lv_obj_t *screen, const cooler_cfg_t *cfg)
{
    g_detail = false;
    /* z-order: later parts are drawn on top. */
    gauge_create(screen, cfg);
    status_row_create(screen);
    page_detail_create(screen);
    page_detail_show(false);
    alarm_ui_create(screen);
}

void ui_cooler_update(const ui_model_t *m)
{
    gauge_update(m);
    status_row_update(m);
    page_detail_update(m);
    alarm_ui_update(m);
}

ui_tap_t ui_cooler_tap(const ui_model_t *m)
{
    if (m->alarm != NULL && alarm_state_kind(m->alarm) != ALARM_NONE &&
        !alarm_state_acked(m->alarm)) {
        return UI_TAP_ACK;
    }
    g_detail = !g_detail;
    page_detail_show(g_detail);
    return UI_TAP_DETAIL;
}

bool ui_cooler_detail_shown(void)
{
    return g_detail;
}
