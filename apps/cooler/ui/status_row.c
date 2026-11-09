/* STUB - replaced by T7c */
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

static lv_obj_t *g_label;
static char      g_txt[96];

void status_row_create(lv_obj_t *parent)
{
    lv_display_t *d = lv_obj_get_display(parent);
    const int32_t h = lv_display_get_vertical_resolution(d);

    g_label = lv_label_create(parent);
    lv_obj_set_style_text_font(g_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_label, UI_COL_DIM, 0);
    lv_obj_align(g_label, LV_ALIGN_BOTTOM_MID, 0, -h / 8);
}

void status_row_update(const ui_model_t *m)
{
    const cooler_status_t *st = m->st;
    const bool manual = st->pump_ovr != OVR_AUTO || st->fan_ovr != OVR_AUTO;
    char buf[sizeof g_txt];

    snprintf(buf, sizeof buf, "PUMP %s | FAN %s | %s | %s",
             st->pump_on ? "ON" : "OFF", st->fan_on ? "ON" : "OFF",
             manual ? "MANUAL" : "AUTO", m->src_label ? m->src_label : "");
    if (strcmp(buf, g_txt) != 0) {
        memcpy(g_txt, buf, sizeof g_txt);
        lv_label_set_text(g_label, buf);
    }
}
