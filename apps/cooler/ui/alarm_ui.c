/* STUB - replaced by T7d */
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

static lv_obj_t *g_panel, *g_title, *g_note;
static int       g_shown = -1;   /* last drawn: -1 unknown, 0 hidden, 1 normal, 2 inverted */
static alarm_kind_t g_kind = ALARM_NONE;

void alarm_ui_create(lv_obj_t *parent)
{
    lv_display_t *d = lv_obj_get_display(parent);
    const int32_t h = lv_display_get_vertical_resolution(d);

    g_panel = lv_obj_create(parent);
    lv_obj_set_size(g_panel, lv_display_get_horizontal_resolution(d), h);
    lv_obj_set_pos(g_panel, 0, 0);
    lv_obj_set_style_radius(g_panel, 0, 0);
    lv_obj_set_style_border_width(g_panel, 0, 0);
    lv_obj_set_style_bg_opa(g_panel, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_panel, LV_OBJ_FLAG_SCROLLABLE);

    g_title = lv_label_create(g_panel);
    lv_obj_set_style_text_font(g_title, &lv_font_montserrat_48, 0);
    lv_obj_align(g_title, LV_ALIGN_CENTER, 0, 0);

    g_note = lv_label_create(g_panel);
    lv_obj_set_style_text_font(g_note, &lv_font_montserrat_24, 0);
    lv_label_set_text(g_note, "PUMP + FAN FORCED ON");
    lv_obj_align(g_note, LV_ALIGN_BOTTOM_MID, 0, -h / 8);

    lv_obj_add_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
}

void alarm_ui_update(const ui_model_t *m)
{
    const alarm_kind_t kind = m->alarm ? alarm_state_kind(m->alarm) : ALARM_NONE;

    if (kind == ALARM_NONE) {
        if (g_shown != 0) {
            lv_obj_add_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
            g_shown = 0;
        }
        g_kind = ALARM_NONE;
        return;
    }

    /* Steady (acked) shows the normal colours; unacked toggles at 1 Hz. */
    const bool acked = alarm_state_acked(m->alarm);
    const int  want  = (acked || alarm_state_blink_on(m->alarm)) ? 1 : 2;

    if (g_shown == want && g_kind == kind) {
        return;
    }
    const lv_color_t base = kind == ALARM_TOO_HOT ? UI_COL_TOO_HOT : UI_COL_DATA_LOST;
    const lv_color_t bg   = want == 1 ? base : UI_COL_FACE;
    const lv_color_t fg   = want == 1 ? UI_COL_FACE : base;

    lv_obj_set_style_bg_color(g_panel, bg, 0);
    lv_obj_set_style_text_color(g_title, fg, 0);
    lv_obj_set_style_text_color(g_note, fg, 0);
    lv_label_set_text(g_title, alarm_kind_text(kind));
    lv_obj_align(g_title, LV_ALIGN_CENTER, 0, 0);
    lv_obj_remove_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
    g_shown = want;
    g_kind  = kind;
}
