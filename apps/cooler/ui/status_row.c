/*
 * Status row: pump and fan icons (bright when ON, dim when OFF, the fan turns while ON),
 * an AUTO/MANUAL badge under each, the heatsink temperature and the CAN source label.
 * It sits in the bottom quarter of the round face, below the gauge's opening. Objects
 * are only touched when the value they show changed.
 */
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

#define ICON_SZ      56
#define HS_HIDDEN    (-1000)
#define COL_OFF      lv_color_hex(0x3A404A)
#define COL_PUMP_ON  UI_COL_COOL
#define COL_FAN_ON   UI_COL_NORMAL
#define COL_MANUAL   UI_COL_HOT

typedef struct {
    lv_obj_t *icon;      /* container, rotated for the fan */
    lv_obj_t *parts[6];  /* filled shapes recoloured with the state */
    int       n_parts;
    lv_obj_t *badge;
    int       state;     /* -1 unknown, 0 off, 1 on */
    int       manual;    /* -1 unknown, 0 auto, 1 manual */
} unit_t;

static unit_t    g_pump, g_fan;
static lv_obj_t *g_hs, *g_src;
static int       g_hs_val;
static char      g_src_txt[64];

static lv_obj_t *plain(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void shape(unit_t *u, int32_t x, int32_t y, int32_t w, int32_t h,
                  int32_t radius, int32_t rot, int32_t pvx, int32_t pvy)
{
    lv_obj_t *o = plain(u->icon, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, COL_OFF, 0);
    lv_obj_set_style_transform_pivot_x(o, pvx, 0);
    lv_obj_set_style_transform_pivot_y(o, pvy, 0);
    lv_obj_set_style_transform_rotation(o, rot, 0);
    u->parts[u->n_parts++] = o;
}

static lv_obj_t *small_label(lv_obj_t *parent, const lv_font_t *f, lv_color_t c,
                             const char *txt, int32_t x, int32_t y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_label_set_text(l, txt);
    lv_obj_align(l, LV_ALIGN_TOP_MID, x, y);
    return l;
}

static void make_unit(lv_obj_t *parent, unit_t *u, const char *name, int32_t dx, int32_t top)
{
    u->icon = plain(parent, ICON_SZ, ICON_SZ);
    lv_obj_align(u->icon, LV_ALIGN_TOP_MID, dx, top);
    u->n_parts = 0;
    u->state = -1;
    u->manual = -1;
    small_label(parent, &lv_font_montserrat_14, UI_COL_DIM, name, dx, top + ICON_SZ + 4);
    u->badge = small_label(parent, &lv_font_montserrat_14, UI_COL_DIM, "AUTO", dx,
                           top + ICON_SZ + 22);
}

static void fan_rot_cb(void *obj, int32_t v)
{
    lv_obj_set_style_transform_rotation((lv_obj_t *)obj, v, 0);
}

static void fan_spin(bool on)
{
    if (on) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, g_fan.icon);
        lv_anim_set_exec_cb(&a, fan_rot_cb);
        lv_anim_set_values(&a, 0, 3600);
        lv_anim_set_duration(&a, 1200);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&a);
    } else {
        lv_anim_delete(g_fan.icon, fan_rot_cb);
        lv_obj_set_style_transform_rotation(g_fan.icon, 0, 0);
    }
}

void status_row_create(lv_obj_t *parent)
{
    lv_display_t *d = lv_obj_get_display(parent);
    const int32_t h = lv_display_get_vertical_resolution(d);
    const int32_t top = h * 77 / 100;
    const int32_t dx = h * 17 / 100;

    make_unit(parent, &g_pump, "PUMP", -dx, top);
    make_unit(parent, &g_fan, "FAN", dx, top);

    /* Pump: a drop, i.e. a square turned 45 degrees on top of a circle. */
    shape(&g_pump, 17, 5, 22, 22, 3, 450, 11, 11);
    shape(&g_pump, 15, 18, 26, 26, LV_RADIUS_CIRCLE, 0, 13, 13);

    /* Fan: four blades around a hub; the container rotates. */
    for (int32_t i = 0; i < 4; i++) {
        shape(&g_fan, 21, 3, 14, 24, LV_RADIUS_CIRCLE, i * 900, 7, 25);
    }
    shape(&g_fan, 23, 23, 10, 10, LV_RADIUS_CIRCLE, 0, 5, 5);
    lv_obj_set_style_transform_pivot_x(g_fan.icon, ICON_SZ / 2, 0);
    lv_obj_set_style_transform_pivot_y(g_fan.icon, ICON_SZ / 2, 0);

    g_hs = small_label(parent, &lv_font_montserrat_20, UI_COL_DIM, "", 0, top + 12);
    lv_obj_add_flag(g_hs, LV_OBJ_FLAG_HIDDEN);
    g_hs_val = HS_HIDDEN;
    g_src = small_label(parent, &lv_font_montserrat_14, UI_COL_DIM, "", 0, top + ICON_SZ + 40);
    lv_obj_set_width(g_src, h * 45 / 100);   /* chord of the round mask at this height */
    lv_obj_set_style_text_align(g_src, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_src, LV_LABEL_LONG_DOT);
    g_src_txt[0] = '\0';
}

static void unit_update(unit_t *u, bool on, bool manual, lv_color_t on_col, bool is_fan)
{
    if (u->state != (on ? 1 : 0)) {
        u->state = on ? 1 : 0;
        for (int i = 0; i < u->n_parts; i++) {
            lv_obj_set_style_bg_color(u->parts[i], on ? on_col : COL_OFF, 0);
        }
        if (is_fan) {
            fan_spin(on);
        }
    }
    if (u->manual != (manual ? 1 : 0)) {
        u->manual = manual ? 1 : 0;
        lv_label_set_text(u->badge, manual ? "MANUAL" : "AUTO");
        lv_obj_set_style_text_color(u->badge, manual ? COL_MANUAL : UI_COL_DIM, 0);
    }
}

void status_row_update(const ui_model_t *m)
{
    const cooler_status_t *st = m->st;

    unit_update(&g_pump, st->pump_on, st->pump_ovr != OVR_AUTO, COL_PUMP_ON, false);
    unit_update(&g_fan, st->fan_on, st->fan_ovr != OVR_AUTO, COL_FAN_ON, true);

    const int hs = st->has_heatsink ? st->heatsink_c : HS_HIDDEN;
    if (hs != g_hs_val) {
        g_hs_val = hs;
        if (hs == HS_HIDDEN) {
            lv_obj_add_flag(g_hs, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text_fmt(g_hs, "HS %d \xC2\xB0" "C", hs);
            lv_obj_remove_flag(g_hs, LV_OBJ_FLAG_HIDDEN);
        }
    }

    char buf[sizeof g_src_txt];
    snprintf(buf, sizeof buf, "%s", m->src_label ? m->src_label : "");
    if (strcmp(buf, g_src_txt) != 0) {
        memcpy(g_src_txt, buf, sizeof g_src_txt);
        lv_label_set_text(g_src, buf);
    }
}
