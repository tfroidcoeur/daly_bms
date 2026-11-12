/*
 * Cooler UI: the alarm overlay, the topmost part of an instance, above everything else in it.
 *
 * Three looks, chosen from the model on every update:
 *
 *   data lost (NO DATA, SENSOR FAULT, BUS OFF, CONFIG INVALID), not acked:
 *       a rotating amber/black hazard-stripe bezel; inside it a round face that
 *       inverts on every blink beat (black with amber text <-> amber with black
 *       text) with a warning triangle, the alarm text and the last valid value
 *       with its age; a steady "PUMP + FAN FORCED ON" pill that never blinks.
 *   TOO HOT, not acked:
 *       a heartbeat (deep red / black, double pulse then a pause) in step with
 *       the 1 Hz blink, a red shockwave ring running outward on every beat, the
 *       temperature large in the middle, "MOTOR TOO HOT", the steady pill.
 *   acked (any kind):
 *       a steady coloured band across the upper part of the circle, no blinking,
 *       so the gauge and the detail page stay usable underneath.
 *
 * Timing: all of it is derived from the model (alarm_state_blink_on and now_ms),
 * never from LVGL timers or lv_anim, so a given model sequence always gives the
 * same pixels and the blink rhythm stays in core (alarm_state). The fastest
 * change is the heartbeat's two pulses per second, below the 3 flashes/s limit.
 *
 * Cost: objects are touched only when the mode, the beat phase, a text or an
 * animation step changes. The two moving parts (the hazard bezel and the
 * shockwave) are custom-drawn and invalidate only a ring of sector rectangles
 * around themselves, never the whole screen; their draw callbacks skip
 * primitives outside the area being redrawn.
 */
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

/* ------------------------------------------------------------ colours */

#define COL_BLACK      lv_color_hex(0x000000)
#define COL_HEART      lv_color_hex(0x9A0010)   /* deep red of the heartbeat pulse */
#define COL_SHOCK      lv_color_hex(0xFF3B50)   /* the shockwave ring */

/* ------------------------------------------------------------ timing (ms) */

/* Hazard bezel: one step of HAZ_STEP_DD tenths of a degree every HAZ_STEP_MS: 10 deg/s. */
#define HAZ_STEP_MS    80u
#define HAZ_STEP_DD    8

/* Heartbeat within the 500 ms ON half of the blink: pulse, gap, pulse, then dark. */
#define HB_P1_END      160u
#define HB_P2_START    280u
#define HB_P2_END      400u

/* Shockwave: starts with each beat, runs to the edge over SHOCK_MS in SHOCK_STEP_MS steps. */
#define SHOCK_MS       720u
#define SHOCK_STEP_MS  40u

/* ------------------------------------------------------------ geometry */

#define DD_FULL        3600                     /* a full turn in tenths of a degree */
#define HAZ_N          30                       /* stripes around the bezel */
#define HAZ_PERIOD     (DD_FULL / HAZ_N)        /* 12 deg */
#define HAZ_EXT        12                       /* stripe overrun past each radius, px */
#define INV_SECTORS    16                       /* sector rectangles per ring invalidation */

/* ------------------------------------------------------------ helpers */

/* sin of an angle in tenths of a degree, scaled to LV_TRIGO_SIN_MAX, interpolated. */
static int32_t sin_dd(int32_t dd)
{
    dd %= DD_FULL;
    if (dd < 0) {
        dd += DD_FULL;
    }
    const int32_t deg = dd / 10, frac = dd % 10;
    const int32_t s0 = lv_trigo_sin((int16_t)deg);
    const int32_t s1 = lv_trigo_sin((int16_t)(deg + 1));
    return s0 + (s1 - s0) * frac / 10;
}

/* The face's centre in absolute coordinates, which drawing and invalidation use. */
static lv_point_t centre_abs(const alarm_ui_t *ov)
{
    lv_area_t c;
    lv_obj_get_coords(ov->root, &c);
    return (lv_point_t){ c.x1 + ov->cx, c.y1 + ov->cy };
}

static lv_point_precise_t polar(lv_point_t c, int32_t r, int32_t dd)
{
    lv_point_precise_t p;
    p.x = c.x + ((r * sin_dd(dd + 900)) >> LV_TRIGO_SHIFT);
    p.y = c.y + ((r * sin_dd(dd)) >> LV_TRIGO_SHIFT);
    return p;
}

/*
 * Invalidate the ring r_in..r_out around the centre as INV_SECTORS sector bounding
 * boxes instead of one full-screen box. Sector edges fall on the axes (16 divides
 * 4 quadrants), so each sector's extremes are at its four corners.
 */
static void invalidate_ring(const alarm_ui_t *ov, lv_obj_t *obj, int32_t r_in, int32_t r_out)
{
    const lv_point_t c = centre_abs(ov);
    if (r_in < 0) {
        r_in = 0;
    }
    for (int32_t i = 0; i < INV_SECTORS; i++) {
        const int32_t a0 = i * (DD_FULL / INV_SECTORS);
        const int32_t a1 = a0 + DD_FULL / INV_SECTORS;
        const lv_point_precise_t p[4] = {
            polar(c, r_in, a0), polar(c, r_in, a1), polar(c, r_out, a0), polar(c, r_out, a1),
        };
        lv_area_t a = { p[0].x, p[0].y, p[0].x, p[0].y };
        for (int k = 1; k < 4; k++) {
            a.x1 = LV_MIN(a.x1, p[k].x);
            a.y1 = LV_MIN(a.y1, p[k].y);
            a.x2 = LV_MAX(a.x2, p[k].x);
            a.y2 = LV_MAX(a.y2, p[k].y);
        }
        a.x1 -= 2;
        a.y1 -= 2;
        a.x2 += 2;
        a.y2 += 2;
        lv_obj_invalidate_area(obj, &a);
    }
}

/* Half the chord of a circle of radius r at dy from its centre. */
static int32_t half_chord(int32_t r, int32_t dy)
{
    if (dy <= -r || dy >= r) {
        return 0;
    }
    return lv_sqrt32((uint32_t)(r * r - dy * dy));
}

/* Width available for a centred line of height h, centred dy from the circle's centre. */
static int32_t fit_width(int32_t r, int32_t dy, int32_t h, int32_t margin)
{
    const int32_t top = half_chord(r, dy - h / 2), bot = half_chord(r, dy + h / 2);
    return 2 * LV_MIN(top, bot) - 2 * margin;
}

static int32_t text_w(const char *txt, const lv_font_t *f)
{
    lv_point_t sz;
    lv_text_get_size(&sz, txt, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x;
}

/*
 * Set a centred label to the biggest size that fits inside the circle of radius r:
 * Montserrat 48 scaled up to max_scale (256 = 1x), else 48, 32 or 28 unscaled.
 */
static void set_label_fitted(lv_obj_t *label, const char *txt, int32_t r, int32_t dy,
                             int32_t margin, int32_t max_scale)
{
    static const lv_font_t *const fonts[] = {
        &lv_font_montserrat_48, &lv_font_montserrat_32, &lv_font_montserrat_28,
    };
    const size_t nf = sizeof fonts / sizeof fonts[0];
    const lv_font_t *f = fonts[nf - 1];
    int32_t scale = 256;

    const int32_t w48 = text_w(txt, fonts[0]);
    for (int32_t s = max_scale; s > 256; s -= 16) {
        if (w48 * s / 256 <= fit_width(r, dy, 56 * s / 256, margin)) {
            scale = s;
            f = fonts[0];
            break;
        }
    }
    if (scale == 256) {
        for (size_t i = 0; i < nf; i++) {
            if (text_w(txt, fonts[i]) <=
                fit_width(r, dy, lv_font_get_line_height(fonts[i]), margin)) {
                f = fonts[i];
                break;
            }
        }
    }
    lv_obj_set_style_text_font(label, f, 0);
    lv_obj_set_style_transform_scale(label, scale, 0);
    lv_label_set_text(label, txt);
}

static void show(lv_obj_t *o, bool on)
{
    if (on) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

/* A plain, invisible, non-interactive object: taps go to the UI below. */
static lv_obj_t *bare(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_transform_pivot_x(l, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(l, lv_pct(50), 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return l;
}

static bool area_meets(const lv_area_t *a, const lv_area_t *clip)
{
    return a->x1 <= clip->x2 && a->x2 >= clip->x1 && a->y1 <= clip->y2 && a->y2 >= clip->y1;
}

/* ------------------------------------------------------------ custom drawing */

/*
 * Slanted amber stripes on the black bezel. Each is one thick line at 45 degrees to the
 * radius, running past both radii: the face covers its inner end and the edge of the
 * round panel its outer end, so the stripes look cut along the circles.
 */
static void ring_draw_cb(lv_event_t *e)
{
    const alarm_ui_t *ov = lv_event_get_user_data(e);
    const lv_point_t c = centre_abs(ov);
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_area_t clip = layer->_clip_area;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = UI_COL_DATA_LOST;
    d.opa = LV_OPA_COVER;
    d.width = ov->haz_lw;
    const int32_t r0 = ov->haz_in - HAZ_EXT, r1 = ov->haz_out + HAZ_EXT;
    const int32_t m = ov->haz_lw;

    for (int32_t i = 0; i < HAZ_N; i++) {
        const int32_t a = ov->haz_off + i * HAZ_PERIOD;
        d.p1 = polar(c, r0, a);
        d.p2 = polar(c, r1, a + ov->haz_skew);
        const lv_area_t bb = {
            LV_MIN(d.p1.x, d.p2.x) - m, LV_MIN(d.p1.y, d.p2.y) - m,
            LV_MAX(d.p1.x, d.p2.x) + m, LV_MAX(d.p1.y, d.p2.y) + m,
        };
        if (area_meets(&bb, &clip)) {
            lv_draw_line(layer, &d);
        }
    }
}

static void shock_draw_cb(lv_event_t *e)
{
    const alarm_ui_t *ov = lv_event_get_user_data(e);
    if (ov->shock_step < 0 || ov->shock_opa <= LV_OPA_MIN) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = COL_SHOCK;
    d.opa = ov->shock_opa;
    d.width = ov->shock_w;
    const lv_point_t c = centre_abs(ov);
    d.center.x = c.x;
    d.center.y = c.y;
    d.radius = (uint16_t)ov->shock_r;
    d.start_angle = 0;
    d.end_angle = 360;
    lv_draw_arc(layer, &d);
}

/* Warning triangle: filled in the face's text colour, the "!" cut out in its ground. */
static void warn_draw_cb(lv_event_t *e)
{
    const alarm_ui_t *ov = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(ov->tri, &c);
    const int32_t w = lv_area_get_width(&c), h = lv_area_get_height(&c);
    const int32_t mx = c.x1 + w / 2;

    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.color = ov->tri_fg;
    t.opa = LV_OPA_COVER;
    t.p[0].x = mx;    t.p[0].y = c.y1;
    t.p[1].x = c.x2;  t.p[1].y = c.y2;
    t.p[2].x = c.x1;  t.p[2].y = c.y2;
    lv_draw_triangle(layer, &t);

    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = ov->tri_bg;
    r.radius = LV_RADIUS_CIRCLE;
    const int32_t bw = w / 11;
    lv_area_t bar = { mx - bw / 2, c.y1 + h * 34 / 100, mx + bw / 2, c.y1 + h * 70 / 100 };
    lv_draw_rect(layer, &r, &bar);
    lv_area_t dot = { mx - bw / 2, c.y1 + h * 77 / 100, mx + bw / 2, c.y1 + h * 77 / 100 + bw };
    lv_draw_rect(layer, &r, &dot);
}

/* ------------------------------------------------------------ create */

void alarm_ui_create(cooler_ui_t *ui, lv_obj_t *parent)
{
    alarm_ui_t *ov = &ui->alarm;
    const int32_t w = lv_obj_get_content_width(parent);
    const int32_t h = lv_obj_get_content_height(parent);

    ov->d = LV_MIN(w, h);
    ov->cx = w / 2;
    ov->cy = h / 2;
    ov->haz_out = ov->d / 2 - 1;
    ov->haz_in = ov->haz_out - ov->d / 13;
    /* 45 degree stripes: over its length each stripe advances as far along the circle
     * as it climbs radially (573 tenths of a degree per radian). Amber is half of the
     * period, measured across the slanted stripe (x 0.707). */
    {
        const int32_t r_mid = (ov->haz_out + ov->haz_in) / 2;
        ov->haz_skew = (ov->haz_out - ov->haz_in + 2 * HAZ_EXT) * 573 / r_mid;
        ov->haz_lw = r_mid * 6283 / 1000 / HAZ_N / 2 * 707 / 1000;
    }
    ov->shock_r0 = ov->d * 18 / 100;
    ov->shock_r1 = ov->d / 2;
    ov->shock_w = ov->d / 36;

    /* Created last: above the gauge, the status row and the detail page alike. */
    ov->root = bare(parent);
    lv_obj_set_size(ov->root, w, h);
    lv_obj_set_pos(ov->root, 0, 0);

    ov->full = bare(ov->root);
    lv_obj_set_size(ov->full, ov->d, ov->d);
    lv_obj_center(ov->full);
    lv_obj_set_style_radius(ov->full, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ov->full, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ov->full, COL_BLACK, 0);

    ov->ring = bare(ov->root);
    lv_obj_set_size(ov->ring, ov->d, ov->d);
    lv_obj_center(ov->ring);
    lv_obj_add_event_cb(ov->ring, ring_draw_cb, LV_EVENT_DRAW_MAIN, ov);

    /* Face slightly over the stripes' inner ends so their chords never show. */
    const int32_t face_d = 2 * (ov->haz_in + 2);
    ov->face = bare(ov->root);
    lv_obj_set_size(ov->face, face_d, face_d);
    lv_obj_center(ov->face);
    lv_obj_set_style_radius(ov->face, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ov->face, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ov->face, LV_MAX(3, ov->d / 120), 0);

    ov->tri = bare(ov->face);
    lv_obj_set_size(ov->tri, ov->d * 23 / 100, ov->d * 20 / 100);
    lv_obj_align(ov->tri, LV_ALIGN_CENTER, 0, -ov->d * 17 / 100);
    lv_obj_add_event_cb(ov->tri, warn_draw_cb, LV_EVENT_DRAW_MAIN, ov);

    ov->title = label(ov->face, &lv_font_montserrat_48);
    lv_obj_align(ov->title, LV_ALIGN_CENTER, 0, ov->d * 2 / 100);

    ov->ghost = label(ov->face, &lv_font_montserrat_28);
    lv_obj_align(ov->ghost, LV_ALIGN_CENTER, 0, ov->d * 11 / 100);

    ov->shock = bare(ov->root);
    lv_obj_set_size(ov->shock, ov->d, ov->d);
    lv_obj_center(ov->shock);
    lv_obj_add_event_cb(ov->shock, shock_draw_cb, LV_EVENT_DRAW_MAIN, ov);

    ov->hot_txt = label(ov->root, &lv_font_montserrat_48);
    lv_label_set_text(ov->hot_txt, "MOTOR TOO HOT");
    lv_obj_align(ov->hot_txt, LV_ALIGN_CENTER, 0, -ov->d * 23 / 100);

    /* No font larger than Montserrat 48 is built in: scale it 3x. A transformed label
     * is rendered through a layer, but it only changes with the beat or the value. */
    ov->num = label(ov->root, &lv_font_montserrat_48);
    lv_obj_set_style_transform_scale(ov->num, 3 * 256, 0);
    lv_obj_align(ov->num, LV_ALIGN_CENTER, 0, 0);

    ov->pill = label(ov->root, &lv_font_montserrat_24);
    lv_obj_set_style_bg_opa(ov->pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ov->pill, COL_BLACK, 0);
    lv_obj_set_style_text_color(ov->pill, UI_COL_TEXT, 0);
    lv_obj_set_style_radius(ov->pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ov->pill, 3, 0);
    lv_obj_set_style_pad_hor(ov->pill, ov->d / 30, 0);
    lv_obj_set_style_pad_ver(ov->pill, ov->d / 80, 0);
    lv_obj_align(ov->pill, LV_ALIGN_CENTER, 0, ov->d * 22 / 100);

    /* Acked: a band across the upper part, clear of the gauge's centre. */
    ov->banner = bare(ov->root);
    lv_obj_set_size(ov->banner, w, ov->d * 26 / 100);
    lv_obj_set_pos(ov->banner, 0, ov->cy - ov->d / 2 + ov->d * 8 / 100);
    lv_obj_set_style_bg_opa(ov->banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(ov->banner, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(ov->banner, 4, 0);
    lv_obj_set_style_border_color(ov->banner, COL_BLACK, 0);

    ov->ban_title = label(ov->banner, &lv_font_montserrat_48);
    lv_obj_align(ov->ban_title, LV_ALIGN_TOP_MID, 0, ov->d * 5 / 100);
    ov->ban_line = label(ov->banner, &lv_font_montserrat_24);
    lv_obj_align(ov->ban_line, LV_ALIGN_TOP_MID, 0, ov->d * 17 / 100);

    show(ov->root, false);
    ov->mode = OV_OFF;
    ov->kind = ALARM_NONE;
    ov->phase = -1;
    ov->haz_step = UINT32_MAX;
    ov->shock_step = -1;
}

/* ------------------------------------------------------------ update */

/*
 * TOO HOT stays raised for clear_holdoff_ms after the band drops, but the cooler only
 * forces the outputs while the band is TOO_HOT on a good source. Say "FORCED ON" only
 * then; otherwise show the real output state.
 */
static void update_outputs_line(alarm_ui_t *ov, const ui_model_t *m, alarm_kind_t kind, lv_obj_t *label)
{
    char t[sizeof ov->out_txt];
    const cooler_status_t *st = m->st;
    if (st == NULL) {
        snprintf(t, sizeof t, "PUMP + FAN FORCED ON");
    } else if (m->outputs_unknown) {
        snprintf(t, sizeof t, "PUMP ? - FAN ?");
    } else if (kind == ALARM_TOO_HOT ? (st->band == BAND_TOO_HOT && st->src == SRC_OK)
                                     : (st->pump_on && st->fan_on)) {
        /* Data-lost alarms force both outputs ON; say so only while both really are. */
        snprintf(t, sizeof t, "%sPUMP + FAN %s", kind == ALARM_CFG_INVALID ? "CONFIG INVALID - " : "",
                 kind == ALARM_CFG_INVALID ? "ON" : "FORCED ON");
    } else {
        snprintf(t, sizeof t, "PUMP %s - FAN %s", st->pump_on ? "ON" : "OFF",
                 st->fan_on ? "ON" : "OFF");
    }
    if (strcmp(t, ov->out_txt) != 0) {
        memcpy(ov->out_txt, t, sizeof ov->out_txt);
        lv_label_set_text(label, ov->out_txt);
    }
}

/* Show the objects of a mode; called on a change of mode or kind. */
static void enter(alarm_ui_t *ov, ov_mode_t mode, alarm_kind_t kind)
{
    const bool lost = mode == OV_LOST, hot = mode == OV_HOT;

    show(ov->root, mode != OV_OFF);
    show(ov->full, lost || hot);
    show(ov->ring, lost);
    show(ov->face, lost);
    show(ov->shock, hot);
    show(ov->num, hot);
    show(ov->hot_txt, hot);
    show(ov->pill, lost || hot);
    show(ov->banner, mode == OV_BANNER);

    ov->phase = -1;
    ov->haz_step = UINT32_MAX;
    ov->shock_step = -1;
    ov->prev_blink = false;
    ov->ghost_txt[0] = '\0';
    ov->num_txt[0] = '\0';
    ov->out_txt[0] = '\0';

    if (mode == OV_OFF) {
        return;
    }
    const lv_color_t accent = kind == ALARM_TOO_HOT ? UI_COL_TOO_HOT : UI_COL_DATA_LOST;
    lv_obj_set_style_border_color(ov->pill, accent, 0);
    /* The outputs line (pill or banner) is filled each loop by update_outputs_line(). */

    if (lost) {
        set_label_fitted(ov->title, alarm_kind_text(kind), ov->haz_in, ov->d * 2 / 100, ov->d / 30, 384);
        lv_label_set_text(ov->ghost, "");
    } else if (hot) {
        lv_obj_set_style_bg_color(ov->full, COL_BLACK, 0);
    } else {
        /* Banner: amber with black text for data lost, red with white for too hot. */
        lv_obj_set_style_bg_color(ov->banner, accent, 0);
        const lv_color_t fg = kind == ALARM_TOO_HOT ? UI_COL_TEXT : COL_BLACK;
        lv_obj_set_style_text_color(ov->ban_title, fg, 0);
        lv_obj_set_style_text_color(ov->ban_line, fg, 0);
        char t[48];
        snprintf(t, sizeof t, LV_SYMBOL_WARNING " %s", alarm_kind_text(kind));
        const int32_t dy = lv_obj_get_y(ov->banner) + ov->d * 5 / 100 + 25 - ov->cy;
        set_label_fitted(ov->ban_title, t, ov->d / 2, dy, ov->d / 25, 256);
    }
}

static void fmt_age(char *buf, size_t n, uint32_t ms)
{
    const uint32_t s = ms / 1000u;
    if (s < 120u) {
        snprintf(buf, n, "%lu s", (unsigned long)s);
    } else if (s < 7200u) {
        snprintf(buf, n, "%lu min", (unsigned long)(s / 60u));
    } else {
        snprintf(buf, n, "%lu h", (unsigned long)(s / 3600u));
    }
}

static void update_lost(alarm_ui_t *ov, const ui_model_t *m, bool blink)
{
    /* The face inverts on every beat: amber while the blink is ON, black while OFF. */
    const int phase = blink ? 1 : 0;
    if (phase != ov->phase) {
        ov->phase = phase;
        const lv_color_t bg = blink ? UI_COL_DATA_LOST : COL_BLACK;
        const lv_color_t fg = blink ? COL_BLACK : UI_COL_DATA_LOST;
        lv_obj_set_style_bg_color(ov->face, bg, 0);
        lv_obj_set_style_border_color(ov->face, fg, 0);
        lv_obj_set_style_text_color(ov->title, fg, 0);
        lv_obj_set_style_text_color(ov->ghost, fg, 0);
        ov->tri_fg = fg;
        ov->tri_bg = bg;
        lv_obj_invalidate(ov->tri);
    }

    char ghost[sizeof ov->ghost_txt] = "";
    if (m->st != NULL && m->st->have_valid && m->st->valid_age_ms != UINT32_MAX) {
        char age[16];
        fmt_age(age, sizeof age, m->st->valid_age_ms);
        snprintf(ghost, sizeof ghost, "last %d\xC2\xB0" "C - %s ago", (int)m->st->motor_c, age);
    }
    if (strcmp(ghost, ov->ghost_txt) != 0) {
        memcpy(ov->ghost_txt, ghost, sizeof ov->ghost_txt);
        lv_label_set_text(ov->ghost, ov->ghost_txt);
    }

    const uint32_t step = m->now_ms / HAZ_STEP_MS;
    if (step != ov->haz_step) {
        const bool first = ov->haz_step == UINT32_MAX;
        ov->haz_step = step;
        ov->haz_off = (int32_t)((step % (uint32_t)HAZ_PERIOD) * (uint32_t)HAZ_STEP_DD % (uint32_t)HAZ_PERIOD);
        if (!first) {
            invalidate_ring(ov, ov->ring, ov->haz_in - 2, ov->haz_out + HAZ_EXT + ov->haz_lw / 2 + 2);
        }
    }
}

static void update_hot(alarm_ui_t *ov, const ui_model_t *m, bool blink)
{
    /* A beat begins when the blink turns ON; entering mid-OFF waits for the next one. */
    if (blink && !ov->prev_blink) {
        ov->beat_t0 = m->now_ms;
    } else if (!blink && ov->phase < 0) {
        ov->beat_t0 = m->now_ms - SHOCK_MS;
    }
    ov->prev_blink = blink;
    const uint32_t t = m->now_ms - ov->beat_t0;

    const bool red = blink && (t < HB_P1_END || (t >= HB_P2_START && t < HB_P2_END));
    if ((int)red != ov->phase) {
        ov->phase = (int)red;
        lv_obj_set_style_bg_color(ov->full, red ? COL_HEART : COL_BLACK, 0);
        const lv_color_t fg = red ? UI_COL_TEXT : UI_COL_TOO_HOT;
        lv_obj_set_style_text_color(ov->num, fg, 0);
        lv_obj_set_style_text_color(ov->hot_txt, fg, 0);
    }

    char num[sizeof ov->num_txt] = "";
    if (m->st != NULL && m->st->have_valid) {
        snprintf(num, sizeof num, "%d\xC2\xB0" "C", (int)m->st->motor_c);
    } else {
        snprintf(num, sizeof num, "--");
    }
    if (strcmp(num, ov->num_txt) != 0) {
        memcpy(ov->num_txt, num, sizeof ov->num_txt);
        lv_label_set_text(ov->num, ov->num_txt);
    }

    const int32_t step = t < SHOCK_MS ? (int32_t)(t / SHOCK_STEP_MS) : -1;
    if (step != ov->shock_step) {
        const int32_t old_r = ov->shock_r;
        const bool was = ov->shock_step >= 0;
        ov->shock_step = step;
        int32_t lo = INT32_MAX, hi = INT32_MIN;
        if (was) {
            lo = old_r;
            hi = old_r;
        }
        if (step >= 0) {
            const int32_t el = step * (int32_t)SHOCK_STEP_MS;
            ov->shock_r = ov->shock_r0 + (ov->shock_r1 - ov->shock_r0) * el / (int32_t)SHOCK_MS;
            ov->shock_opa = (lv_opa_t)(255 - 255 * el / (int32_t)SHOCK_MS);
            lo = LV_MIN(lo, ov->shock_r);
            hi = LV_MAX(hi, ov->shock_r);
        }
        /* Old and new ring as one band: at most INV_SECTORS areas per step. */
        if (lo <= hi) {
            invalidate_ring(ov, ov->shock, lo - ov->shock_w - 2, hi + 2);
        }
    }
}

void alarm_ui_update(cooler_ui_t *ui, const ui_model_t *m)
{
    alarm_ui_t *ov = &ui->alarm;
    const alarm_kind_t kind = m->alarm != NULL ? alarm_state_kind(m->alarm) : ALARM_NONE;

    ov_mode_t mode = OV_OFF;
    if (kind != ALARM_NONE) {
        mode = alarm_state_acked(m->alarm) ? OV_BANNER
             : kind == ALARM_TOO_HOT        ? OV_HOT
                                            : OV_LOST;
    }
    if (mode != ov->mode || kind != ov->kind) {
        ov->mode = mode;
        ov->kind = kind;
        enter(ov, mode, kind);
    }

    const bool blink = kind != ALARM_NONE && alarm_state_blink_on(m->alarm);
    if (mode == OV_LOST) {
        update_lost(ov, m, blink);
    } else if (mode == OV_HOT) {
        update_hot(ov, m, blink);
    }
    if (mode == OV_LOST || mode == OV_HOT) {
        update_outputs_line(ov, m, kind, ov->pill);
    } else if (mode == OV_BANNER) {
        update_outputs_line(ov, m, kind, ov->ban_line);
    }
}
