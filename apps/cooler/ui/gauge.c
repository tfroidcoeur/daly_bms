/* STUB - replaced by T7b */
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

static lv_obj_t *g_arc, *g_temp, *g_band;
static char      g_temp_txt[16], g_band_txt[16];

void gauge_create(lv_obj_t *parent, const cooler_cfg_t *cfg)
{
    lv_display_t *d = lv_obj_get_display(parent);
    const int32_t w = lv_display_get_horizontal_resolution(d);
    const int32_t h = lv_display_get_vertical_resolution(d);
    const int32_t s = (w < h ? w : h) * 9 / 10;

    lv_obj_set_style_bg_color(parent, UI_COL_FACE, 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

    g_arc = lv_arc_create(parent);
    lv_obj_set_size(g_arc, s, s);
    lv_obj_center(g_arc);
    lv_arc_set_bg_angles(g_arc, 135, 45);
    lv_arc_set_range(g_arc, 0, cfg->gauge_max);
    lv_arc_set_value(g_arc, 0);
    lv_obj_remove_style(g_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(g_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(g_arc, s / 14, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_arc, s / 14, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_arc, UI_COL_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_arc, UI_COL_DIM, LV_PART_INDICATOR);

    g_temp = lv_label_create(parent);
    lv_obj_set_style_text_font(g_temp, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(g_temp, UI_COL_TEXT, 0);
    lv_obj_align(g_temp, LV_ALIGN_CENTER, 0, -h / 20);

    g_band = lv_label_create(parent);
    lv_obj_set_style_text_font(g_band, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(g_band, UI_COL_DIM, 0);
    lv_obj_align(g_band, LV_ALIGN_CENTER, 0, h / 10);
}

static lv_color_t band_color(cooler_band_t b)
{
    switch (b) {
    case BAND_COOL:   return UI_COL_COOL;
    case BAND_NORMAL: return UI_COL_NORMAL;
    case BAND_HOT:    return UI_COL_HOT;
    default:          return UI_COL_TOO_HOT;
    }
}

static const char *band_name(cooler_band_t b)
{
    switch (b) {
    case BAND_COOL:   return "COOL";
    case BAND_NORMAL: return "NORMAL";
    case BAND_HOT:    return "HOT";
    default:          return "TOO HOT";
    }
}

/* Only touch LVGL when the text actually changed. */
static void set_text(lv_obj_t *l, char *cache, size_t n, const char *txt)
{
    if (strncmp(cache, txt, n) != 0) {
        snprintf(cache, n, "%s", txt);
        lv_label_set_text(l, txt);
    }
}

void gauge_update(const ui_model_t *m)
{
    const cooler_status_t *st = m->st;
    const bool ok = st->have_valid && st->src == SRC_OK;
    char buf[16];

    if (ok) {
        snprintf(buf, sizeof buf, "%d C", (int)st->motor_c);
        int v = st->motor_c;
        if (v < 0) v = 0;
        if (v > m->cfg->gauge_max) v = m->cfg->gauge_max;
        lv_arc_set_value(g_arc, v);
        lv_obj_set_style_arc_color(g_arc, band_color(st->band), LV_PART_INDICATOR);
    } else {
        snprintf(buf, sizeof buf, "--");
        lv_arc_set_value(g_arc, 0);
    }
    set_text(g_temp, g_temp_txt, sizeof g_temp_txt, buf);
    set_text(g_band, g_band_txt, sizeof g_band_txt, ok ? band_name(st->band) : "");
}
