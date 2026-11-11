/*
 * The battery graphic of the dashboard's centre column. See bms_battery.h.
 *
 * Objects, in z-order: the terminal cap and the body (the outline) as children
 * of a plain root; inside the body a "tank" that clips the fill to the inner
 * rounded corners, the fill itself, its glowing top edge, and the offline
 * message. The caller's content goes into the body after these, so it sits on
 * top of the fill.
 */
#include "bms_battery.h"

#include <stdio.h>
#include <string.h>

#include "ui_cooler.h"   /* ui_breath_level */
#include "ui_theme.h"

#define COL_OUTLINE    lv_color_hex(0xD8DEE6)
#define COL_INSIDE     lv_color_hex(0x10141A)   /* faintly lighter than the face */

#define SOC_RED_X10    200
#define SOC_AMBER_X10  400

#define FILL_OPA       ((lv_opa_t)110)   /* flat: a gradient bands in RGB565 */
#define EDGE_OPA_MIN   ((lv_opa_t)110)          /* breathing low point */
#define EDGE_OPA_STILL ((lv_opa_t)230)
#define DASH_OPA       ((lv_opa_t)150)

struct bms_battery {
    lv_obj_t *root, *cap, *body, *tank, *fill, *edge, *msg;
    lv_timer_t *breath_tmr;
    int32_t bw;                 /* outline width */
    int32_t inner_h;            /* body content height */
    int32_t fill_px;
    int     soc_x10;
    bool    charging, online, breathing;
    lv_color_t col;
    char    msg_txt[32];
};

static lv_color_t soc_color(int soc_x10)
{
    return soc_x10 < SOC_RED_X10 ? UI_COL_TOO_HOT : soc_x10 < SOC_AMBER_X10 ? UI_COL_HOT
                                                                              : UI_COL_NORMAL;
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* ------------------------------------------------------------------ dashed outline */

/*
 * LVGL lays the dash pattern on absolute coordinates, so a line that starts or
 * ends mid-period gets a sliver of a dash. Trim both ends to whole dashes.
 */
static int32_t dash_from(int32_t v, int32_t period)
{
    return (v + period - 1) / period * period;
}

static int32_t dash_to(int32_t v, int32_t period, int32_t dash)
{
    return (v - dash + 1) / period * period + dash - 1;
}

static void dash_hline(lv_layer_t *layer, lv_draw_line_dsc_t *d, int32_t x0, int32_t x1, int32_t y)
{
    const int32_t p = d->dash_width + d->dash_gap;
    x0 = dash_from(x0, p);
    x1 = dash_to(x1, p, d->dash_width);
    d->p1.x = x0;
    d->p1.y = y;
    d->p2.x = x1;
    d->p2.y = y;
    lv_draw_line(layer, d);
}

static void dash_vline(lv_layer_t *layer, lv_draw_line_dsc_t *d, int32_t x, int32_t y0, int32_t y1)
{
    const int32_t p = d->dash_width + d->dash_gap;
    y0 = dash_from(y0, p);
    y1 = dash_to(y1, p, d->dash_width);
    d->p1.x = x;
    d->p1.y = y0;
    d->p2.x = x;
    d->p2.y = y1;
    lv_draw_line(layer, d);
}

/* One dash in the middle of a rounded corner, centred on angle `mid`. */
static void dash_corner(lv_layer_t *layer, lv_draw_arc_dsc_t *a, int32_t cx, int32_t cy, int32_t mid)
{
    a->center.x = cx;
    a->center.y = cy;
    a->start_angle = (lv_value_precise_t)(mid - 20);
    a->end_angle = (lv_value_precise_t)(mid + 20);
    lv_draw_arc(layer, a);
}

static void dash_dsc(lv_draw_line_dsc_t *d, int32_t w)
{
    lv_draw_line_dsc_init(d);
    d->color = UI_COL_DIM;
    d->opa = DASH_OPA;
    d->width = w;
    d->dash_width = w * 3;
    d->dash_gap = w * 2;
}

/*
 * The body's outline as dashes: dashed straight edges, one dash per rounded
 * corner. Drawn on the border band, with the border itself made transparent,
 * so the content area never moves.
 */
static void draw_body_dashed(lv_obj_t *obj, lv_layer_t *layer, int32_t w)
{
    lv_area_t c;
    lv_obj_get_coords(obj, &c);
    const int32_t r = LV_MIN(lv_obj_get_style_radius(obj, 0), LV_MIN(lv_area_get_width(&c),
                                                                    lv_area_get_height(&c)) / 2);
    const int32_t h = w / 2;

    lv_draw_line_dsc_t d;
    dash_dsc(&d, w);
    const int32_t gap = d.dash_gap;
    dash_hline(layer, &d, c.x1 + r + gap, c.x2 - r - gap, c.y1 + h);
    dash_hline(layer, &d, c.x1 + r + gap, c.x2 - r - gap, c.y2 - h + 1);
    dash_vline(layer, &d, c.x1 + h, c.y1 + r + gap, c.y2 - r - gap);
    dash_vline(layer, &d, c.x2 - h + 1, c.y1 + r + gap, c.y2 - r - gap);

    if (r > h) {
        lv_draw_arc_dsc_t a;
        lv_draw_arc_dsc_init(&a);
        a.color = d.color;
        a.opa = DASH_OPA;
        a.width = w;
        a.radius = (uint16_t)r;
        const int32_t lx = c.x1 + r, rx = c.x2 - r + 1, ty = c.y1 + r, by = c.y2 - r + 1;
        dash_corner(layer, &a, rx, ty, 315);
        dash_corner(layer, &a, lx, ty, 225);
        dash_corner(layer, &a, lx, by, 135);
        dash_corner(layer, &a, rx, by, 45);
    }
}

/* The cap offline: one dashed line along its top. */
static void draw_cap_dashed(lv_obj_t *obj, lv_layer_t *layer, int32_t w)
{
    lv_area_t c;
    lv_obj_get_coords(obj, &c);
    lv_draw_line_dsc_t d;
    dash_dsc(&d, w);
    dash_hline(layer, &d, c.x1, c.x2, c.y1 + w / 2);
}

static void outline_draw_cb(lv_event_t *e)
{
    bms_battery_t *b = lv_event_get_user_data(e);
    if (b->online) {
        return;
    }
    lv_obj_t *obj = lv_event_get_current_target(e);
    if (obj == b->cap) {
        draw_cap_dashed(obj, lv_event_get_layer(e), b->bw);
    } else {
        draw_body_dashed(obj, lv_event_get_layer(e), b->bw);
    }
}

/* ------------------------------------------------------------------ fill and pulse */

static void edge_opa(bms_battery_t *b, lv_opa_t opa)
{
    lv_obj_set_style_bg_opa(b->edge, opa, 0);
    lv_obj_set_style_shadow_opa(b->edge, (lv_opa_t)(opa * 3 / 5), 0);
}

static void breath_tick(lv_timer_t *t)
{
    bms_battery_t *b = lv_timer_get_user_data(t);
    const int32_t k = ui_breath_level(lv_tick_get());
    edge_opa(b, (lv_opa_t)(EDGE_OPA_MIN + (((LV_OPA_COVER - EDGE_OPA_MIN) * k) >> LV_TRIGO_SHIFT)));
}

static void breath_enable(bms_battery_t *b, bool on)
{
    if (on == b->breathing) {
        return;
    }
    b->breathing = on;
    if (on) {
        lv_timer_resume(b->breath_tmr);
        breath_tick(b->breath_tmr);
    } else {
        lv_timer_pause(b->breath_tmr);
        edge_opa(b, EDGE_OPA_STILL);
    }
}

static void apply(bms_battery_t *b)
{
    const int32_t h = b->inner_h;
    b->fill_px = b->online ? (h * b->soc_x10 + 500) / 1000 : 0;

    lv_obj_set_height(b->fill, b->fill_px);
    lv_obj_set_y(b->fill, h - b->fill_px);
    lv_obj_set_style_bg_color(b->fill, b->col, 0);

    const int32_t eh = lv_obj_get_height(b->edge);
    lv_obj_set_y(b->edge, LV_MAX(0, h - b->fill_px - eh / 2));
    lv_obj_set_style_bg_color(b->edge, lv_color_mix(lv_color_white(), b->col, 90), 0);
    lv_obj_set_style_shadow_color(b->edge, b->col, 0);
    if (b->fill_px > 0 && b->fill_px < h) {
        lv_obj_remove_flag(b->edge, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(b->edge, LV_OBJ_FLAG_HIDDEN);
    }
    /* breathe only while the edge shows */
    breath_enable(b, b->online && b->charging && b->fill_px > 0 && b->fill_px < h);

    lv_obj_set_style_border_opa(b->body, b->online ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(b->cap, b->online ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_opa(b->body, b->fill_px > 0 ? (lv_opa_t)40 : LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_color(b->body, b->col, 0);
    if (b->online) {
        lv_obj_add_flag(b->msg, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(b->msg, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ------------------------------------------------------------------ create */

bms_battery_t *bms_battery_create(lv_obj_t *parent)
{
    bms_battery_t *b = lv_malloc_zeroed(sizeof *b);
    if (b == NULL) {
        return NULL;
    }
    lv_obj_update_layout(parent);
    const int32_t pw = lv_obj_get_content_width(parent);
    const int32_t ph = lv_obj_get_content_height(parent);

    /* the cap is 4 % of the body height on top of it; margins all round */
    const int32_t mx = pw * 5 / 100, my = ph * 2 / 100;
    const int32_t body_h = (ph - 2 * my) * 100 / 104;
    const int32_t cap_h = body_h * 4 / 100;
    const int32_t body_w = pw - 2 * mx;
    const int32_t cap_w = body_w * 30 / 100;
    const int32_t top = my + (ph - 2 * my - body_h - cap_h) / 2;

    b->bw = LV_MAX(4, body_w / 50);
    const int32_t pad = LV_MAX(4, b->bw * 3 / 4);
    const int32_t radius = body_w / 9;

    b->root = plain(parent);
    lv_obj_set_size(b->root, pw, ph);

    b->cap = plain(b->root);
    lv_obj_set_size(b->cap, cap_w, cap_h + radius);  /* tucked under the body's top edge */
    lv_obj_set_pos(b->cap, mx + (body_w - cap_w) / 2, top);
    lv_obj_set_style_radius(b->cap, LV_MAX(2, cap_h / 3), 0);
    lv_obj_set_style_bg_color(b->cap, COL_OUTLINE, 0);
    lv_obj_set_style_bg_opa(b->cap, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(b->cap, outline_draw_cb, LV_EVENT_DRAW_MAIN, b);

    b->body = plain(b->root);
    lv_obj_set_size(b->body, body_w, body_h);
    lv_obj_set_pos(b->body, mx, top + cap_h);
    lv_obj_set_style_radius(b->body, radius, 0);
    lv_obj_set_style_bg_color(b->body, COL_INSIDE, 0);
    lv_obj_set_style_bg_opa(b->body, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b->body, b->bw, 0);
    lv_obj_set_style_border_color(b->body, COL_OUTLINE, 0);
    lv_obj_set_style_shadow_width(b->body, b->bw * 4, 0);
    lv_obj_set_style_pad_all(b->body, pad, 0);
    lv_obj_add_event_cb(b->body, outline_draw_cb, LV_EVENT_DRAW_MAIN, b);
    lv_obj_update_layout(b->body);

    const int32_t iw = lv_obj_get_content_width(b->body);
    b->inner_h = lv_obj_get_content_height(b->body);

    b->tank = plain(b->body);
    lv_obj_set_size(b->tank, iw, b->inner_h);
    lv_obj_set_style_radius(b->tank, LV_MAX(0, radius - b->bw - pad), 0);
    lv_obj_set_style_clip_corner(b->tank, true, 0);

    b->fill = plain(b->tank);
    lv_obj_set_size(b->fill, iw, 0);
    lv_obj_set_style_bg_opa(b->fill, FILL_OPA, 0);

    const int32_t eh = LV_MAX(3, b->bw / 2);
    b->edge = plain(b->tank);
    lv_obj_set_size(b->edge, iw, eh);
    lv_obj_set_style_shadow_width(b->edge, b->bw * 3, 0);
    lv_obj_set_style_shadow_spread(b->edge, eh / 2, 0);

    b->msg = lv_label_create(b->body);
    lv_obj_set_style_text_font(b->msg, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(b->msg, UI_COL_DIM, 0);
    lv_obj_set_style_text_letter_space(b->msg, 3, 0);
    lv_obj_align(b->msg, LV_ALIGN_CENTER, 0, 0);
    bms_battery_set_message(b, NULL);

    b->breath_tmr = lv_timer_create(breath_tick, UI_BREATH_TICK_MS, b);
    lv_timer_pause(b->breath_tmr);

    b->soc_x10 = 0;
    b->online = true;
    b->col = soc_color(0);
    edge_opa(b, EDGE_OPA_STILL);
    apply(b);
    return b;
}

/* ------------------------------------------------------------------ setters */

void bms_battery_set_soc(bms_battery_t *b, int soc_x10, bool charging, bool online)
{
    soc_x10 = soc_x10 < 0 ? 0 : soc_x10 > 1000 ? 1000 : soc_x10;
    if (soc_x10 == b->soc_x10 && charging == b->charging && online == b->online) {
        return;
    }
    const bool outline_changed = online != b->online;
    b->soc_x10 = soc_x10;
    b->charging = charging;
    b->online = online;
    b->col = soc_color(soc_x10);
    apply(b);
    if (outline_changed) {
        lv_obj_invalidate(b->root);
    }
}

void bms_battery_set_message(bms_battery_t *b, const char *txt)
{
    char buf[sizeof b->msg_txt];
    snprintf(buf, sizeof buf, "%s", txt != NULL ? txt : "OFFLINE");
    if (strcmp(buf, b->msg_txt) != 0) {
        memcpy(b->msg_txt, buf, sizeof buf);
        lv_label_set_text(b->msg, buf);
    }
}

lv_obj_t *bms_battery_body(bms_battery_t *b)
{
    return b->body;
}

int32_t bms_battery_fill_px(const bms_battery_t *b)
{
    return b->fill_px;
}
