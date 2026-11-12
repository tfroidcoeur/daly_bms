/*
 * Status row: pump and fan icons (bright when ON, dim when OFF; while ON the fan turns and
 * the pump, drawn as an Archimedes screw in a tube, turns and now and then drips a few drops of water
 * from the top end of the tube),
 * an AUTO/MANUAL badge under each, the heatsink temperature and the CAN source label.
 * It sits in the bottom quarter of the round face, below the gauge's opening, with the
 * side label (L / R) if there is one. Objects are only touched when the value they show
 * changed.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

#define ICON_SZ      56
#define SCREW_PITCH  9
#define HS_HIDDEN    (-1000)
#define COL_OFF      lv_color_hex(0x3A404A)
#define COL_PUMP_ON  UI_COL_COOL
#define COL_FAN_ON   UI_COL_NORMAL
#define COL_MANUAL   UI_COL_HOT
#define COL_WATER    lv_color_hex(0xA8ECFF)
#define DROP_X       52     /* the drop, just past the top end of the tube */
#define DROP_Y0      15
#define DROP_FALL    26
#define DROP_W       9
#define DROP_H       12
#define DROP_STEP_X  3      /* each drop starts this much right of the previous one */
#define DROP_ROOM    (8 + (PUMP_DROPS - 1) * DROP_STEP_X)   /* extra icon width for the drops */
#define DROP_MS      900    /* one drop, from swelling to gone */
#define DROP_PERIOD_MS 1500 /* each drop falls once per period */
/*
 * When each drop starts within the period: slightly uneven gaps (280, 480,
 * 250, 490 ms) so the dripping looks natural; 4 x 900 / 1500 keeps 2-3 drops
 * in view at any time.
 */
static const uint16_t drop_lag[PUMP_DROPS] = { 0, 280, 760, 1010 };

static lv_obj_t *plain(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void shape(row_unit_t *u, lv_obj_t *parent, int32_t x, int32_t y, int32_t w,
                  int32_t h, int32_t radius, int32_t rot, int32_t pvx, int32_t pvy)
{
    lv_obj_t *o = plain(parent, w, h);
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

static void make_unit(lv_obj_t *parent, row_unit_t *u, const char *name, int32_t dx, int32_t top)
{
    u->icon = plain(parent, ICON_SZ, ICON_SZ);
    lv_obj_align(u->icon, LV_ALIGN_TOP_MID, dx, top);
    u->moving = u->icon;
    for (int i = 0; i < PUMP_DROPS; i++) {
        u->drop[i] = NULL;
    }
    u->n_parts = 0;
    u->state = -1;
    u->manual = -1;
    small_label(parent, &lv_font_montserrat_14, UI_COL_DIM, name, dx, top + ICON_SZ + 4);
    u->badge = small_label(parent, &lv_font_montserrat_14, UI_COL_DIM, "AUTO", dx,
                           top + ICON_SZ + 22);
}

static void rot_cb(void *obj, int32_t v)
{
    lv_obj_set_style_transform_rotation((lv_obj_t *)obj, v, 0);
}

static void x_cb(void *obj, int32_t v)
{
    lv_obj_set_x((lv_obj_t *)obj, v);
}

/* The fan turns a full circle; the screw's flights slide one pitch up the tube. */
static void unit_animate(lv_obj_t *obj, bool on, bool is_fan)
{
    lv_anim_exec_xcb_t cb = is_fan ? rot_cb : x_cb;
    if (on) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, obj);
        lv_anim_set_exec_cb(&a, cb);
        if (is_fan) {
            lv_anim_set_values(&a, 0, 3600);
            lv_anim_set_duration(&a, 1200);
        } else {
            lv_anim_set_values(&a, -SCREW_PITCH, 0);
            lv_anim_set_duration(&a, 400);
        }
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&a);
    } else {
        lv_anim_delete(obj, cb);
        cb(obj, is_fan ? 0 : -SCREW_PITCH);
    }
}

/* The drop: progress 0..100 swells it out of the tube end, then it falls and fades. */
static void drop_cb(void *obj, int32_t v)
{
    lv_obj_t *o = obj;
    const int32_t x0 = DROP_X + (int32_t)(intptr_t)lv_obj_get_user_data(o);
    const int32_t grow = v < 25 ? v * 100 / 25 : 100;          /* percent of full size */
    const int32_t fall = v < 25 ? 0 : (v - 25) * (v - 25) * DROP_FALL / (75 * 75);
    lv_obj_set_size(o, DROP_W * grow / 100 + 1, DROP_H * grow / 100 + 1);
    lv_obj_set_pos(o, x0 + (DROP_W - lv_obj_get_width(o)) / 2, DROP_Y0 + fall);
    lv_obj_set_style_opa(o, v < 80 ? LV_OPA_COVER : (lv_opa_t)((100 - v) * 255 / 20), 0);
}

/* Each drop starts `lag` ms in, then repeats every DROP_PERIOD_MS. */
static void drop_animate(lv_obj_t *drop, bool on, uint32_t lag)
{
    lv_anim_delete(drop, drop_cb);
    if (on) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, drop);
        lv_anim_set_exec_cb(&a, drop_cb);
        lv_anim_set_values(&a, 0, 100);
        lv_anim_set_duration(&a, DROP_MS);
        lv_anim_set_delay(&a, lag);
        lv_anim_set_repeat_delay(&a, DROP_PERIOD_MS - DROP_MS);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&a);
    } else {
        lv_obj_set_style_opa(drop, LV_OPA_TRANSP, 0);
    }
}

void status_row_create(cooler_ui_t *ui, lv_obj_t *parent, const char *side_label)
{
    status_row_t *r = &ui->row;
    const int32_t h = lv_obj_get_content_height(parent);
    const int32_t top = h * 77 / 100;
    const int32_t dx = h * 17 / 100;

    make_unit(parent, &r->pump, "PUMP", -dx, top);
    make_unit(parent, &r->fan, "FAN", dx, top);

    /* Pump: an Archimedes screw in a tilted tube. The tube (two walls and the shaft) is
     * one container turned 30 degrees; the slanted flights sit in a strip clipped to the
     * inside of the tube, and while ON the strip slides one pitch along it, over and over,
     * so the screw seems to turn and carry water up. A few drops of water fall from the top end
     * of the tube now and then, each a little later and further right than the last (see drop_cb). */
    lv_obj_set_width(r->pump.icon, ICON_SZ + DROP_ROOM);   /* room for the drop, on the right */
    lv_obj_align(r->pump.icon, LV_ALIGN_TOP_MID, -dx + DROP_ROOM / 2, top);
    lv_obj_t *tube = plain(r->pump.icon, 48, 30);
    lv_obj_set_pos(tube, 4, 13);
    lv_obj_set_style_transform_pivot_x(tube, 24, 0);
    lv_obj_set_style_transform_pivot_y(tube, 15, 0);
    lv_obj_set_style_transform_rotation(tube, -300, 0);
    lv_obj_t *inside = plain(tube, 40, 24);
    lv_obj_set_pos(inside, 4, 3);
    lv_obj_t *strip = plain(inside, 40 + SCREW_PITCH, 24);
    lv_obj_set_pos(strip, -SCREW_PITCH, 0);
    for (int32_t x = 0; x <= 40 + SCREW_PITCH - 4; x += SCREW_PITCH) {
        shape(&r->pump, strip, x, -2, 4, 28, 2, -330, 2, 14);     /* flight */
    }
    shape(&r->pump, tube, 2, 0, 44, 3, 1, 0, 0, 0);             /* tube wall, top */
    shape(&r->pump, tube, 2, 27, 44, 3, 1, 0, 0, 0);            /* tube wall, bottom */
    shape(&r->pump, tube, 0, 14, 48, 3, 1, 0, 0, 0);            /* shaft */
    r->pump.moving = strip;
    for (int i = 0; i < PUMP_DROPS; i++) {
        lv_obj_t *drop = plain(r->pump.icon, DROP_W, DROP_H);
        lv_obj_set_user_data(drop, (void *)(intptr_t)(i * DROP_STEP_X));   /* x offset */
        lv_obj_set_pos(drop, DROP_X + i * DROP_STEP_X, DROP_Y0);
        lv_obj_set_style_radius(drop, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(drop, COL_WATER, 0);
        lv_obj_set_style_bg_opa(drop, LV_OPA_COVER, 0);
        lv_obj_set_style_opa(drop, LV_OPA_TRANSP, 0);
        r->pump.drop[i] = drop;
    }

    /* Fan: four blades around a hub; the container rotates. */
    lv_obj_t *fi = r->fan.icon;
    for (int32_t i = 0; i < 4; i++) {
        shape(&r->fan, fi, 21, 3, 14, 24, LV_RADIUS_CIRCLE, i * 900, 7, 25);
    }
    shape(&r->fan, fi, 23, 23, 10, 10, LV_RADIUS_CIRCLE, 0, 5, 5);
    lv_obj_set_style_transform_pivot_x(fi, ICON_SZ / 2, 0);
    lv_obj_set_style_transform_pivot_y(fi, ICON_SZ / 2, 0);
    r->fan.moving = fi;

    r->hs = small_label(parent, &lv_font_montserrat_20, UI_COL_DIM, "", 0, top + 12);
    lv_obj_add_flag(r->hs, LV_OBJ_FLAG_HIDDEN);
    r->hs_val = HS_HIDDEN;
    r->src = small_label(parent, &lv_font_montserrat_14, UI_COL_DIM, "", 0, top + ICON_SZ + 40);
    lv_obj_set_width(r->src, h * 45 / 100);   /* chord of the round mask at this height */
    lv_obj_set_style_text_align(r->src, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(r->src, LV_LABEL_LONG_DOT);
    r->src_txt[0] = '\0';

    if (side_label != NULL) {
        small_label(parent, &lv_font_montserrat_24, UI_COL_TEXT, side_label, 0, top + 44);
    }
}

static void unit_update(row_unit_t *u, bool on, bool manual, lv_color_t on_col, bool is_fan)
{
    if (u->state != (on ? 1 : 0)) {
        u->state = on ? 1 : 0;
        for (int i = 0; i < u->n_parts; i++) {
            lv_obj_set_style_bg_color(u->parts[i], on ? on_col : COL_OFF, 0);
        }
        unit_animate(u->moving, on, is_fan);
        for (int i = 0; i < PUMP_DROPS; i++) {
            if (u->drop[i] != NULL) {
                drop_animate(u->drop[i], on, drop_lag[i]);
            }
        }
    }
    if (u->manual != (manual ? 1 : 0)) {
        u->manual = manual ? 1 : 0;
        lv_label_set_text(u->badge, manual ? "MANUAL" : "AUTO");
        lv_obj_set_style_text_color(u->badge, manual ? COL_MANUAL : UI_COL_DIM, 0);
    }
}

void status_row_update(cooler_ui_t *ui, const ui_model_t *m)
{
    status_row_t *r = &ui->row;
    const cooler_status_t *st = m->st;

    unit_update(&r->pump, st->pump_on, st->pump_ovr != OVR_AUTO, COL_PUMP_ON, false);
    unit_update(&r->fan, st->fan_on, st->fan_ovr != OVR_AUTO, COL_FAN_ON, true);

    const int hs = st->has_heatsink ? st->heatsink_c : HS_HIDDEN;
    if (hs != r->hs_val) {
        r->hs_val = hs;
        if (hs == HS_HIDDEN) {
            lv_obj_add_flag(r->hs, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text_fmt(r->hs, "HS %d \xC2\xB0" "C", hs);
            lv_obj_remove_flag(r->hs, LV_OBJ_FLAG_HIDDEN);
        }
    }

    char buf[sizeof r->src_txt];
    snprintf(buf, sizeof buf, "%s", m->src_label ? m->src_label : "");
    if (strcmp(buf, r->src_txt) != 0) {
        memcpy(r->src_txt, buf, sizeof r->src_txt);
        lv_label_set_text(r->src, buf);
    }
}
