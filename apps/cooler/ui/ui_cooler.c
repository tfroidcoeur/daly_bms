#include "ui_cooler.h"

#include "ui_parts.h"

cooler_ui_t *ui_cooler_create(lv_obj_t *parent, const cooler_cfg_t *cfg, const char *side_label)
{
    cooler_ui_t *ui = lv_malloc_zeroed(sizeof *ui);
    if (ui == NULL) {
        return NULL;
    }
    /* The parts size themselves from the parent's content area. */
    lv_obj_update_layout(parent);
    /* z-order: later parts are drawn on top. */
    gauge_create(ui, parent, cfg);
    status_row_create(ui, parent, side_label);
    page_detail_create(ui, parent);
    page_detail_show(ui, false);
    alarm_ui_create(ui, parent);
    return ui;
}

void ui_cooler_update(cooler_ui_t *ui, const ui_model_t *m)
{
    gauge_update(ui, m);
    status_row_update(ui, m);
    page_detail_update(ui, m);
    alarm_ui_update(ui, m);
}

ui_tap_t ui_cooler_tap(cooler_ui_t *ui, const ui_model_t *m)
{
    if (m->alarm != NULL && alarm_state_kind(m->alarm) != ALARM_NONE &&
        !alarm_state_acked(m->alarm)) {
        return UI_TAP_ACK;
    }
    ui_cooler_show_detail(ui, !ui->detail_shown);
    return UI_TAP_DETAIL;
}

bool ui_cooler_detail_shown(const cooler_ui_t *ui)
{
    return ui->detail_shown;
}

void ui_cooler_show_detail(cooler_ui_t *ui, bool on)
{
    if (on == ui->detail_shown) {
        return;
    }
    ui->detail_shown = on;
    page_detail_show(ui, on);
}

const char *ui_cooler_value_text(const cooler_ui_t *ui)
{
    return gauge_value_text(ui);
}
