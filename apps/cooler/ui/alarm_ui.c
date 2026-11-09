/*
 * Cooler UI: the alarm overlay, on the display's top layer above everything else.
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

typedef enum { OV_OFF, OV_LOST, OV_HOT, OV_BANNER } ov_mode_t;

static int32_t g_d;                 /* diameter of the round display */
static int32_t g_cx, g_cy;          /* its centre, absolute (the top layer is at 0,0) */
static int32_t g_haz_out, g_haz_in, g_haz_skew, g_haz_lw;
static int32_t g_shock_r0, g_shock_r1, g_shock_w;

static lv_obj_t *g_root;
static lv_obj_t *g_full;            /* opaque disc: bezel ground / heartbeat */
static lv_obj_t *g_ring;            /* hazard stripes (custom draw) */
static lv_obj_t *g_face, *g_tri, *g_title, *g_ghost;
static lv_obj_t *g_shock;           /* shockwave ring (custom draw) */
static lv_obj_t *g_num, *g_hot_txt;
static lv_obj_t *g_pill;            /* steady "PUMP + FAN FORCED ON" */
static lv_obj_t *g_banner, *g_ban_title, *g_ban_line;

static ov_mode_t    g_mode = OV_OFF;
static alarm_kind_t g_kind = ALARM_NONE;
static int          g_phase = -1;   /* LOST: face inverted; HOT: red pulse; -1 = unknown */
static uint32_t     g_haz_step = UINT32_MAX;
static int32_t      g_haz_off;      /* bezel rotation, tenths of a degree */
static bool         g_prev_blink;
static uint32_t     g_beat_t0;      /* now_ms when the current heartbeat began */
static int32_t      g_shock_step = -1;
static int32_t      g_shock_r;      /* outer radius of the shockwave */
static lv_opa_t     g_shock_opa;
static lv_color_t   g_tri_fg, g_tri_bg;
static char         g_ghost_txt[48];
static char         g_num_txt[16];
static char         g_out_txt[40];  /* outputs line shown for TOO HOT */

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

static lv_point_precise_t polar(int32_t r, int32_t dd)
{
    lv_point_precise_t p;
    p.x = g_cx + ((r * sin_dd(dd + 900)) >> LV_TRIGO_SHIFT);
    p.y = g_cy + ((r * sin_dd(dd)) >> LV_TRIGO_SHIFT);
    return p;
}

/*
 * Invalidate the ring r_in..r_out around the centre as INV_SECTORS sector bounding
 * boxes instead of one full-screen box. Sector edges fall on the axes (16 divides
 * 4 quadrants), so each sector's extremes are at its four corners.
 */
static void invalidate_ring(lv_obj_t *obj, int32_t r_in, int32_t r_out)
{
    if (r_in < 0) {
        r_in = 0;
    }
    for (int32_t i = 0; i < INV_SECTORS; i++) {
        const int32_t a0 = i * (DD_FULL / INV_SECTORS);
        const int32_t a1 = a0 + DD_FULL / INV_SECTORS;
        const lv_point_precise_t p[4] = {
            polar(r_in, a0), polar(r_in, a1), polar(r_out, a0), polar(r_out, a1),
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
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_area_t clip = layer->_clip_area;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = UI_COL_DATA_LOST;
    d.opa = LV_OPA_COVER;
    d.width = g_haz_lw;
    const int32_t r0 = g_haz_in - HAZ_EXT, r1 = g_haz_out + HAZ_EXT;
    const int32_t m = g_haz_lw;

    for (int32_t i = 0; i < HAZ_N; i++) {
        const int32_t a = g_haz_off + i * HAZ_PERIOD;
        d.p1 = polar(r0, a);
        d.p2 = polar(r1, a + g_haz_skew);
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
    if (g_shock_step < 0 || g_shock_opa <= LV_OPA_MIN) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = COL_SHOCK;
    d.opa = g_shock_opa;
    d.width = g_shock_w;
    d.center.x = g_cx;
    d.center.y = g_cy;
    d.radius = (uint16_t)g_shock_r;
    d.start_angle = 0;
    d.end_angle = 360;
    lv_draw_arc(layer, &d);
}

/* Warning triangle: filled in the face's text colour, the "!" cut out in its ground. */
static void warn_draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(g_tri, &c);
    const int32_t w = lv_area_get_width(&c), h = lv_area_get_height(&c);
    const int32_t mx = c.x1 + w / 2;

    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.color = g_tri_fg;
    t.opa = LV_OPA_COVER;
    t.p[0].x = mx;    t.p[0].y = c.y1;
    t.p[1].x = c.x2;  t.p[1].y = c.y2;
    t.p[2].x = c.x1;  t.p[2].y = c.y2;
    lv_draw_triangle(layer, &t);

    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = g_tri_bg;
    r.radius = LV_RADIUS_CIRCLE;
    const int32_t bw = w / 11;
    lv_area_t bar = { mx - bw / 2, c.y1 + h * 34 / 100, mx + bw / 2, c.y1 + h * 70 / 100 };
    lv_draw_rect(layer, &r, &bar);
    lv_area_t dot = { mx - bw / 2, c.y1 + h * 77 / 100, mx + bw / 2, c.y1 + h * 77 / 100 + bw };
    lv_draw_rect(layer, &r, &dot);
}

/* ------------------------------------------------------------ create */

void alarm_ui_create(lv_obj_t *parent)
{
    lv_display_t *disp = lv_obj_get_display(parent);
    const int32_t w = lv_display_get_horizontal_resolution(disp);
    const int32_t h = lv_display_get_vertical_resolution(disp);

    g_d = LV_MIN(w, h);
    g_cx = w / 2;
    g_cy = h / 2;
    g_haz_out = g_d / 2 - 1;
    g_haz_in = g_haz_out - g_d / 13;
    /* 45 degree stripes: over its length each stripe advances as far along the circle
     * as it climbs radially (573 tenths of a degree per radian). Amber is half of the
     * period, measured across the slanted stripe (x 0.707). */
    {
        const int32_t r_mid = (g_haz_out + g_haz_in) / 2;
        g_haz_skew = (g_haz_out - g_haz_in + 2 * HAZ_EXT) * 573 / r_mid;
        g_haz_lw = r_mid * 6283 / 1000 / HAZ_N / 2 * 707 / 1000;
    }
    g_shock_r0 = g_d * 18 / 100;
    g_shock_r1 = g_d / 2;
    g_shock_w = g_d / 36;

    /* Above the screen, the status row and the detail page alike. */
    g_root = bare(lv_display_get_layer_top(disp));
    lv_obj_set_size(g_root, w, h);
    lv_obj_set_pos(g_root, 0, 0);

    g_full = bare(g_root);
    lv_obj_set_size(g_full, g_d, g_d);
    lv_obj_center(g_full);
    lv_obj_set_style_radius(g_full, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_full, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(g_full, COL_BLACK, 0);

    g_ring = bare(g_root);
    lv_obj_set_size(g_ring, g_d, g_d);
    lv_obj_center(g_ring);
    lv_obj_add_event_cb(g_ring, ring_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Face slightly over the stripes' inner ends so their chords never show. */
    const int32_t face_d = 2 * (g_haz_in + 2);
    g_face = bare(g_root);
    lv_obj_set_size(g_face, face_d, face_d);
    lv_obj_center(g_face);
    lv_obj_set_style_radius(g_face, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_face, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_face, LV_MAX(3, g_d / 120), 0);

    g_tri = bare(g_face);
    lv_obj_set_size(g_tri, g_d * 23 / 100, g_d * 20 / 100);
    lv_obj_align(g_tri, LV_ALIGN_CENTER, 0, -g_d * 17 / 100);
    lv_obj_add_event_cb(g_tri, warn_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    g_title = label(g_face, &lv_font_montserrat_48);
    lv_obj_align(g_title, LV_ALIGN_CENTER, 0, g_d * 2 / 100);

    g_ghost = label(g_face, &lv_font_montserrat_28);
    lv_obj_align(g_ghost, LV_ALIGN_CENTER, 0, g_d * 11 / 100);

    g_shock = bare(g_root);
    lv_obj_set_size(g_shock, g_d, g_d);
    lv_obj_center(g_shock);
    lv_obj_add_event_cb(g_shock, shock_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    g_hot_txt = label(g_root, &lv_font_montserrat_48);
    lv_label_set_text(g_hot_txt, "MOTOR TOO HOT");
    lv_obj_align(g_hot_txt, LV_ALIGN_CENTER, 0, -g_d * 23 / 100);

    /* No font larger than Montserrat 48 is built in: scale it 3x. A transformed label
     * is rendered through a layer, but it only changes with the beat or the value. */
    g_num = label(g_root, &lv_font_montserrat_48);
    lv_obj_set_style_transform_scale(g_num, 3 * 256, 0);
    lv_obj_align(g_num, LV_ALIGN_CENTER, 0, 0);

    g_pill = label(g_root, &lv_font_montserrat_24);
    lv_obj_set_style_bg_opa(g_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(g_pill, COL_BLACK, 0);
    lv_obj_set_style_text_color(g_pill, UI_COL_TEXT, 0);
    lv_obj_set_style_radius(g_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_pill, 3, 0);
    lv_obj_set_style_pad_hor(g_pill, g_d / 30, 0);
    lv_obj_set_style_pad_ver(g_pill, g_d / 80, 0);
    lv_obj_align(g_pill, LV_ALIGN_CENTER, 0, g_d * 22 / 100);

    /* Acked: a band across the upper part, clear of the gauge's centre. */
    g_banner = bare(g_root);
    lv_obj_set_size(g_banner, w, g_d * 26 / 100);
    lv_obj_set_pos(g_banner, 0, g_cy - g_d / 2 + g_d * 8 / 100);
    lv_obj_set_style_bg_opa(g_banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(g_banner, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(g_banner, 4, 0);
    lv_obj_set_style_border_color(g_banner, COL_BLACK, 0);

    g_ban_title = label(g_banner, &lv_font_montserrat_48);
    lv_obj_align(g_ban_title, LV_ALIGN_TOP_MID, 0, g_d * 5 / 100);
    g_ban_line = label(g_banner, &lv_font_montserrat_24);
    lv_obj_align(g_ban_line, LV_ALIGN_TOP_MID, 0, g_d * 17 / 100);

    show(g_root, false);
    g_mode = OV_OFF;
}

/* ------------------------------------------------------------ update */

static const char *pill_text(alarm_kind_t k)
{
    return k == ALARM_CFG_INVALID ? "CONFIG INVALID - PUMP + FAN ON" : "PUMP + FAN FORCED ON";
}

/*
 * TOO HOT stays raised for clear_holdoff_ms after the band drops, but the cooler only
 * forces the outputs while the band is TOO_HOT on a good source. Say "FORCED ON" only
 * then; otherwise show the real output state.
 */
static void update_outputs_line(const ui_model_t *m, lv_obj_t *label)
{
    char t[sizeof g_out_txt];
    const cooler_status_t *st = m->st;
    if (st == NULL) {
        snprintf(t, sizeof t, "PUMP + FAN FORCED ON");
    } else if (st->band == BAND_TOO_HOT && st->src == SRC_OK) {
        snprintf(t, sizeof t, "PUMP + FAN FORCED ON");
    } else {
        snprintf(t, sizeof t, "PUMP %s - FAN %s", st->pump_on ? "ON" : "OFF",
                 st->fan_on ? "ON" : "OFF");
    }
    if (strcmp(t, g_out_txt) != 0) {
        memcpy(g_out_txt, t, sizeof g_out_txt);
        lv_label_set_text(label, g_out_txt);
    }
}

/* Show the objects of a mode; called on a change of mode or kind. */
static void enter(ov_mode_t mode, alarm_kind_t kind)
{
    const bool lost = mode == OV_LOST, hot = mode == OV_HOT;

    show(g_root, mode != OV_OFF);
    show(g_full, lost || hot);
    show(g_ring, lost);
    show(g_face, lost);
    show(g_shock, hot);
    show(g_num, hot);
    show(g_hot_txt, hot);
    show(g_pill, lost || hot);
    show(g_banner, mode == OV_BANNER);

    g_phase = -1;
    g_haz_step = UINT32_MAX;
    g_shock_step = -1;
    g_prev_blink = false;
    g_ghost_txt[0] = '\0';
    g_num_txt[0] = '\0';
    g_out_txt[0] = '\0';

    if (mode == OV_OFF) {
        return;
    }
    const lv_color_t accent = kind == ALARM_TOO_HOT ? UI_COL_TOO_HOT : UI_COL_DATA_LOST;
    lv_obj_set_style_border_color(g_pill, accent, 0);
    if (kind != ALARM_TOO_HOT) {   /* TOO HOT: update_outputs_line() fills it each loop */
        lv_label_set_text(g_pill, pill_text(kind));
    }

    if (lost) {
        set_label_fitted(g_title, alarm_kind_text(kind), g_haz_in, g_d * 2 / 100, g_d / 30, 384);
        lv_label_set_text(g_ghost, "");
    } else if (hot) {
        lv_obj_set_style_bg_color(g_full, COL_BLACK, 0);
    } else {
        /* Banner: amber with black text for data lost, red with white for too hot. */
        lv_obj_set_style_bg_color(g_banner, accent, 0);
        const lv_color_t fg = kind == ALARM_TOO_HOT ? UI_COL_TEXT : COL_BLACK;
        lv_obj_set_style_text_color(g_ban_title, fg, 0);
        lv_obj_set_style_text_color(g_ban_line, fg, 0);
        char t[48];
        snprintf(t, sizeof t, LV_SYMBOL_WARNING " %s", alarm_kind_text(kind));
        const int32_t dy = lv_obj_get_y(g_banner) + g_d * 5 / 100 + 25 - g_cy;
        set_label_fitted(g_ban_title, t, g_d / 2, dy, g_d / 25, 256);
        if (kind != ALARM_TOO_HOT) {
            lv_label_set_text(g_ban_line, pill_text(kind));
        }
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

static void update_lost(const ui_model_t *m, bool blink)
{
    /* The face inverts on every beat: amber while the blink is ON, black while OFF. */
    const int phase = blink ? 1 : 0;
    if (phase != g_phase) {
        g_phase = phase;
        const lv_color_t bg = blink ? UI_COL_DATA_LOST : COL_BLACK;
        const lv_color_t fg = blink ? COL_BLACK : UI_COL_DATA_LOST;
        lv_obj_set_style_bg_color(g_face, bg, 0);
        lv_obj_set_style_border_color(g_face, fg, 0);
        lv_obj_set_style_text_color(g_title, fg, 0);
        lv_obj_set_style_text_color(g_ghost, fg, 0);
        g_tri_fg = fg;
        g_tri_bg = bg;
        lv_obj_invalidate(g_tri);
    }

    char ghost[sizeof g_ghost_txt] = "";
    if (m->st != NULL && m->st->have_valid && m->st->valid_age_ms != UINT32_MAX) {
        char age[16];
        fmt_age(age, sizeof age, m->st->valid_age_ms);
        snprintf(ghost, sizeof ghost, "last %d\xC2\xB0" "C - %s ago", (int)m->st->motor_c, age);
    }
    if (strcmp(ghost, g_ghost_txt) != 0) {
        memcpy(g_ghost_txt, ghost, sizeof g_ghost_txt);
        lv_label_set_text(g_ghost, g_ghost_txt);
    }

    const uint32_t step = m->now_ms / HAZ_STEP_MS;
    if (step != g_haz_step) {
        const bool first = g_haz_step == UINT32_MAX;
        g_haz_step = step;
        g_haz_off = (int32_t)((step % (uint32_t)HAZ_PERIOD) * (uint32_t)HAZ_STEP_DD % (uint32_t)HAZ_PERIOD);
        if (!first) {
            invalidate_ring(g_ring, g_haz_in - 2, g_haz_out + HAZ_EXT + g_haz_lw / 2 + 2);
        }
    }
}

static void update_hot(const ui_model_t *m, bool blink)
{
    /* A beat begins when the blink turns ON; entering mid-OFF waits for the next one. */
    if (blink && !g_prev_blink) {
        g_beat_t0 = m->now_ms;
    } else if (!blink && g_phase < 0) {
        g_beat_t0 = m->now_ms - SHOCK_MS;
    }
    g_prev_blink = blink;
    const uint32_t t = m->now_ms - g_beat_t0;

    const bool red = blink && (t < HB_P1_END || (t >= HB_P2_START && t < HB_P2_END));
    if ((int)red != g_phase) {
        g_phase = (int)red;
        lv_obj_set_style_bg_color(g_full, red ? COL_HEART : COL_BLACK, 0);
        const lv_color_t fg = red ? UI_COL_TEXT : UI_COL_TOO_HOT;
        lv_obj_set_style_text_color(g_num, fg, 0);
        lv_obj_set_style_text_color(g_hot_txt, fg, 0);
    }

    char num[sizeof g_num_txt] = "";
    if (m->st != NULL && m->st->have_valid) {
        snprintf(num, sizeof num, "%d\xC2\xB0" "C", (int)m->st->motor_c);
    } else {
        snprintf(num, sizeof num, "--");
    }
    if (strcmp(num, g_num_txt) != 0) {
        memcpy(g_num_txt, num, sizeof g_num_txt);
        lv_label_set_text(g_num, g_num_txt);
    }

    const int32_t step = t < SHOCK_MS ? (int32_t)(t / SHOCK_STEP_MS) : -1;
    if (step != g_shock_step) {
        const int32_t old_r = g_shock_r;
        const bool was = g_shock_step >= 0;
        g_shock_step = step;
        int32_t lo = INT32_MAX, hi = INT32_MIN;
        if (was) {
            lo = old_r;
            hi = old_r;
        }
        if (step >= 0) {
            const int32_t el = step * (int32_t)SHOCK_STEP_MS;
            g_shock_r = g_shock_r0 + (g_shock_r1 - g_shock_r0) * el / (int32_t)SHOCK_MS;
            g_shock_opa = (lv_opa_t)(255 - 255 * el / (int32_t)SHOCK_MS);
            lo = LV_MIN(lo, g_shock_r);
            hi = LV_MAX(hi, g_shock_r);
        }
        /* Old and new ring as one band: at most INV_SECTORS areas per step. */
        if (lo <= hi) {
            invalidate_ring(g_shock, lo - g_shock_w - 2, hi + 2);
        }
    }

    update_outputs_line(m, g_pill);
}

void alarm_ui_update(const ui_model_t *m)
{
    const alarm_kind_t kind = m->alarm != NULL ? alarm_state_kind(m->alarm) : ALARM_NONE;

    ov_mode_t mode = OV_OFF;
    if (kind != ALARM_NONE) {
        mode = alarm_state_acked(m->alarm) ? OV_BANNER
             : kind == ALARM_TOO_HOT        ? OV_HOT
                                            : OV_LOST;
    }
    if (mode != g_mode || kind != g_kind) {
        g_mode = mode;
        g_kind = kind;
        enter(mode, kind);
    }

    const bool blink = kind != ALARM_NONE && alarm_state_blink_on(m->alarm);
    if (mode == OV_LOST) {
        update_lost(m, blink);
    } else if (mode == OV_HOT) {
        update_hot(m, blink);
    } else if (mode == OV_BANNER && kind == ALARM_TOO_HOT) {
        update_outputs_line(m, g_ban_line);
    }
    /* Otherwise the banner is steady and OV_OFF is hidden: nothing to do per loop. */
}
