/* STUB - replaced by T7c */
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

static lv_obj_t *g_panel, *g_label;
static char      g_txt[640];

void page_detail_create(lv_obj_t *parent)
{
    lv_display_t *d = lv_obj_get_display(parent);

    g_panel = lv_obj_create(parent);
    lv_obj_set_size(g_panel, lv_display_get_horizontal_resolution(d),
                    lv_display_get_vertical_resolution(d));
    lv_obj_set_pos(g_panel, 0, 0);
    lv_obj_set_style_radius(g_panel, 0, 0);
    lv_obj_set_style_border_width(g_panel, 0, 0);
    lv_obj_set_style_bg_color(g_panel, UI_COL_FACE, 0);
    lv_obj_set_style_bg_opa(g_panel, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_panel, LV_OBJ_FLAG_SCROLLABLE);

    g_label = lv_label_create(g_panel);
    lv_obj_set_style_text_font(g_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_label, UI_COL_TEXT, 0);
    lv_obj_align(g_label, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
}

void page_detail_show(bool on)
{
    if (on) {
        lv_obj_remove_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
    }
}

static void age_text(char *out, size_t n, uint32_t ms)
{
    if (ms == UINT32_MAX) {
        snprintf(out, n, "never");
    } else {
        snprintf(out, n, "%lu.%01lu s", (unsigned long)(ms / 1000u),
                 (unsigned long)((ms % 1000u) / 100u));
    }
}

void page_detail_update(const ui_model_t *m)
{
    const cooler_cfg_t *c = m->cfg;
    const cooler_status_t *st = m->st;
    char age[24], buf[sizeof g_txt];

    age_text(age, sizeof age, st->sample_age_ms);
    snprintf(buf, sizeof buf,
             "Thresholds C\n"
             "pump on %d / off %d\n"
             "fan on %d / off %d\n"
             "bands: cool <= %d, hot >= %d, too hot >= %d\n\n"
             "Outputs\n"
             "pump %s%s   fan %s%s\n\n"
             "Sample age %s   count %lu\n"
             "min %d C   max %d C\n\n"
             "CAN %s  bitrate %lu\n"
             "rx %lu  overruns %lu  bus errors %lu  bus-off %s",
             c->pump_on, c->pump_off, c->fan_on, c->fan_off,
             c->cool_max, c->hot_min, c->too_hot_min,
             st->pump_on ? "ON" : "OFF", st->pump_ovr != OVR_AUTO ? " (manual)" : "",
             st->fan_on ? "ON" : "OFF", st->fan_ovr != OVR_AUTO ? " (manual)" : "",
             age, (unsigned long)st->sample_count,
             st->have_valid ? st->min_c : 0, st->have_valid ? st->max_c : 0,
             m->src_label ? m->src_label : "", (unsigned long)m->bitrate,
             (unsigned long)m->can.rx_frames, (unsigned long)m->can.rx_overruns,
             (unsigned long)m->can.bus_errors, m->can.bus_off ? "yes" : "no");
    if (strcmp(buf, g_txt) != 0) {
        memcpy(g_txt, buf, sizeof g_txt);
        lv_label_set_text(g_label, buf);
    }
}
