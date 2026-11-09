/*
 * The motor temperature gauge, neon style.
 *
 * A 270 degree ring (0 .. cfg->gauge_max, opening at the bottom) split into four
 * band segments at the configured thresholds. Each segment is a dim arc for its
 * full span plus a lit stack (two soft glow arcs, the bright arc, a near-white
 * inner edge) that ends at the current value, so the ring fills like a bar graph.
 * A glowing needle and hub point at the value; fill and needle animate together.
 * Tick marks and labels come from an lv_scale inside the ring; the big number and
 * the band name sit below the hub, above the opening (the status row lives in
 * the opening).
 *
 * Geometry is derived from the display resolution. gauge_update() runs every loop
 * and only touches LVGL objects whose value changed; threshold and gauge_max
 * changes made at runtime from the console are picked up and re-laid out.
 */
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

LV_FONT_DECLARE(font_cooler_digits_180)

/* ------------------------------------------------------------------ look */

#define RING_START_DEG    135          /* 0 C at the lower left */
#define RING_SPAN_DEG     270
#define ANIM_MS           400u
#define BREATH_PERIOD_MS  2000u
/*
 * 8 fps is plenty for a 2 s breath. Every tick changes the halo's opacity, so the
 * whole ring area (~660 px square at 720) is redrawn on each tick for as long as
 * HOT lasts. TODO(T9a): measure that frame time on the P4.
 */
#define BREATH_TICK_MS    125u
#define BREATH_OPA_MAX    60

#define OPA_DIM           ((lv_opa_t)59)  /* unlit part of a segment: ~23 % */
#define OPA_GLOW_WIDE     18
#define OPA_GLOW_NEAR     52
#define OPA_EDGE          210
#define FACE_TINT_MAX     48              /* centre alpha of the radial band tint */

#define COL_GHOST         lv_color_hex(0x4A4F58)   /* no-data ring and needle */
#define COL_WHITE         lv_color_hex(0xFFFFFF)

#define SEG_N 4
/*
 * Lit arcs per segment. The arcs of the active segment are resized on every
 * animation frame, so this count drives animation cost. TODO(T9a): measure on
 * the P4.
 */
#define LIT_N 4

typedef struct {
    lv_obj_t *dim;          /* the whole segment, ~23 % */
    lv_obj_t *lit[LIT_N];   /* glow wide/near, bright, white-hot inner edge */
    int32_t   lo, hi;       /* segment bounds, degrees C, already clamped */
    int32_t   lit_a0, lit_a1; /* cached lit span in arc degrees; a0 == a1: hidden */
} seg_t;

typedef enum { MODE_INIT, MODE_OK, MODE_NO_DATA } gauge_mode_t;

static struct {
    /* geometry */
    int32_t cx, cy, s;          /* display centre and the smaller side */
    int32_t rc, rw;             /* ring centre-line radius and width */
    int32_t needle_r0, needle_r1, needle_glow_w;

    lv_obj_t *face;             /* radial tint, A8 image */
    lv_draw_buf_t *face_buf;
    lv_obj_t *breath;           /* HOT warning halo */
    lv_timer_t *breath_tmr;
    lv_opa_t  breath_opa;
    seg_t     seg[SEG_N];
    lv_obj_t *scale;
    lv_obj_t *needle_glow, *needle;
    lv_point_precise_t pts_glow[2], pts_core[2];
    lv_obj_t *hub;
    lv_obj_t *num_box, *num, *unit, *band;

    /* cached inputs */
    int16_t   gmax, cool_max, hot_min, too_hot_min;
    gauge_mode_t mode;
    cooler_band_t band_v;
    bool      breathing;
    bool      needle_shown;
    int32_t   cur10;            /* animated value, 1/10 degree C */
    int32_t   target10;
    bool      have_target;
    char      num_txt[8];
    char      band_txt[12];
} g;

/* ------------------------------------------------------------------ helpers */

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

static int32_t clamp32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Value in 1/10 C -> ring angle in 1/10 degree, clamped to the live gauge_max. */
static int32_t angle10_of(int32_t v10)
{
    const int32_t max10 = (int32_t)g.gmax * 10;
    v10 = clamp32(v10, 0, max10);
    return RING_START_DEG * 10 + (RING_SPAN_DEG * 10 * v10 + max10 / 2) / max10;
}

static int32_t angle_of(int32_t v10)
{
    return (angle10_of(v10) + 5) / 10;
}

/* sin/cos of an angle in 1/10 degree, interpolated between whole degrees (Q15). */
static void trig10(int32_t a10, int32_t *c, int32_t *sn)
{
    const int32_t a = a10 / 10, f = a10 % 10;
    const int16_t a0 = (int16_t)(a % 360), a1 = (int16_t)((a + 1) % 360);
    *sn = (lv_trigo_sin(a0) * (10 - f) + lv_trigo_sin(a1) * f) / 10;
    *c  = (lv_trigo_cos(a0) * (10 - f) + lv_trigo_cos(a1) * f) / 10;
}

static lv_obj_t *mk_arc(lv_obj_t *parent, int32_t radius_mid, int32_t width,
                        lv_color_t col, lv_opa_t opa)
{
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_remove_style_all(a);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_SCROLLABLE);
    /* the arc's outer edge sits on the object's edge */
    const int32_t d = 2 * radius_mid + width;
    lv_obj_set_size(a, d, d);
    lv_obj_set_pos(a, g.cx - d / 2, g.cy - d / 2);
    lv_obj_set_style_arc_width(a, width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, col, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, opa, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, false, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 0, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_arc_set_rotation(a, 0);
    lv_arc_set_bg_angles(a, RING_START_DEG, RING_START_DEG + RING_SPAN_DEG - 360);
    return a;
}

/* Show the arc over [a0, a1] in absolute degrees (a0 <= a1 <= a0 + 270); hide if empty. */
static void arc_span(lv_obj_t *a, int32_t a0, int32_t a1)
{
    if (a1 <= a0) {
        lv_obj_add_flag(a, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_arc_set_bg_angles(a, a0 % 360, a1 % 360);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_HIDDEN);
}

static void set_text(lv_obj_t *l, char *cache, size_t n, const char *txt)
{
    if (strncmp(cache, txt, n) != 0) {
        snprintf(cache, n, "%s", txt);
        lv_label_set_text(l, txt);
    }
}

/* ------------------------------------------------------------------ face tint */

/*
 * The face tint is an S x S A8 buffer (~518 KB at 720x720). On the P4, LVGL's
 * malloc must therefore be served from PSRAM; internal RAM cannot hold it.
 */
static void face_create(lv_obj_t *parent)
{
    const int32_t d = g.s;
    g.face_buf = lv_draw_buf_create((uint32_t)d, (uint32_t)d, LV_COLOR_FORMAT_A8, 0);
    if (g.face_buf == NULL) {
        /* no tint: the plain face still works */
        LV_LOG_WARN("gauge: no memory for the %dx%d face tint, drawing without it",
                    (int)d, (int)d);
        return;
    }
    /*
     * alpha = MAX * (1 - r^2/R^2)^2: bright centre, soft fall-off, no sqrt. The
     * opacity is baked in and ordered-dithered over about one RGB565 step, or the
     * faint gradient shows as rings once blended into 16 bit colour.
     */
    static const uint8_t bayer[4][4] = {
        { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 },
    };
    const int32_t r = d / 2;
    const int64_t r2 = (int64_t)r * r;
    for (int32_t y = 0; y < d; y++) {
        uint8_t *row = g.face_buf->data + (uint32_t)y * g.face_buf->header.stride;
        const int64_t dy = y - r;
        for (int32_t x = 0; x < d; x++) {
            const int64_t dx = x - r;
            const int64_t d2 = dx * dx + dy * dy;
            if (d2 >= r2) {
                row[x] = 0;
                continue;
            }
            const int64_t f = 256 - (d2 * 256) / r2;            /* 0 .. 256 */
            /* in 1/16 alpha: MAX * f^2 / 65536, plus 0 .. 15/16 * 8 of dither */
            int64_t a16 = (FACE_TINT_MAX * f * f) >> 12;
            a16 += (int64_t)bayer[y & 3][x & 3] * 8 - 60;
            const int64_t a = a16 < 0 ? 0 : a16 >> 4;
            row[x] = (uint8_t)(a > 255 ? 255 : a);
        }
    }
    g.face = lv_image_create(parent);
    lv_image_set_src(g.face, g.face_buf);
    lv_obj_set_pos(g.face, g.cx - r, g.cy - r);
    lv_obj_remove_flag(g.face, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_image_recolor_opa(g.face, LV_OPA_COVER, 0);
    lv_obj_set_style_image_recolor(g.face, UI_COL_NORMAL, 0);
    lv_obj_add_flag(g.face, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------------------------------------------ HOT breathing */

static void breath_set(lv_opa_t opa)
{
    if (opa != g.breath_opa) {
        g.breath_opa = opa;
        lv_obj_set_style_arc_opa(g.breath, opa, LV_PART_MAIN);
    }
}

static void breath_tick(lv_timer_t *t)
{
    (void)t;
    const uint32_t ph = lv_tick_get() % BREATH_PERIOD_MS;
    const int16_t deg = (int16_t)(ph * 360u / BREATH_PERIOD_MS);
    /* (1 - cos) / 2: starts dark, peaks halfway */
    const int32_t k = (LV_TRIGO_SIN_MAX - lv_trigo_cos(deg)) / 2;   /* 0 .. 32768 */
    breath_set((lv_opa_t)((BREATH_OPA_MAX * k) >> LV_TRIGO_SHIFT));
}

static void breath_enable(bool on)
{
    if (on == g.breathing) {
        return;
    }
    g.breathing = on;
    if (on) {
        lv_obj_remove_flag(g.breath, LV_OBJ_FLAG_HIDDEN);
        lv_timer_resume(g.breath_tmr);
        breath_tick(NULL);
    } else {
        lv_timer_pause(g.breath_tmr);
        breath_set(0);
        lv_obj_add_flag(g.breath, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ------------------------------------------------------------------ layout from cfg */

static void scale_layout(void)
{
    const int32_t gmax = g.gmax;
    const int32_t major = gmax <= 160 ? 20 : 40;
    const int32_t minor = major / 4;
    int32_t span = gmax - gmax % minor;      /* last tick on a minor step */
    uint32_t ticks, every;

    if (span <= 0) {
        span = gmax;
        ticks = 2;
        every = 1;
    } else {
        ticks = (uint32_t)(span / minor) + 1u;
        every = (uint32_t)(major / minor);
    }
    lv_scale_set_range(g.scale, 0, span);
    lv_scale_set_angle_range(g.scale, (uint32_t)(RING_SPAN_DEG * span / gmax));
    lv_scale_set_total_tick_count(g.scale, ticks);
    lv_scale_set_major_tick_every(g.scale, every);
}

static void segments_layout(void)
{
    const int32_t gmax = g.gmax;
    const int32_t b1 = clamp32(g.cool_max, 0, gmax);
    const int32_t b2 = clamp32(g.hot_min, b1, gmax);
    const int32_t b3 = clamp32(g.too_hot_min, b2, gmax);
    const int32_t b[SEG_N + 1] = { 0, b1, b2, b3, gmax };

    for (int i = 0; i < SEG_N; i++) {
        seg_t *sg = &g.seg[i];
        sg->lo = b[i];
        sg->hi = b[i + 1];
        arc_span(sg->dim, angle_of(sg->lo * 10), angle_of(sg->hi * 10));
        sg->lit_a0 = sg->lit_a1 = -1;       /* force the lit stack to refresh */
    }
}

/* ------------------------------------------------------------------ value */

static void needle_place(lv_obj_t *line, lv_point_precise_t pts[2], int32_t c, int32_t sn,
                         int32_t pad)
{
    const int32_t x0 = g.cx + ((g.needle_r0 * c) >> LV_TRIGO_SHIFT);
    const int32_t y0 = g.cy + ((g.needle_r0 * sn) >> LV_TRIGO_SHIFT);
    const int32_t x1 = g.cx + ((g.needle_r1 * c) >> LV_TRIGO_SHIFT);
    const int32_t y1 = g.cy + ((g.needle_r1 * sn) >> LV_TRIGO_SHIFT);
    const int32_t left = LV_MIN(x0, x1) - pad, top = LV_MIN(y0, y1) - pad;

    /* a tight bounding box, so a move only redraws around the needle */
    lv_obj_set_pos(line, left, top);
    lv_obj_set_size(line, LV_ABS(x1 - x0) + 2 * pad + 1, LV_ABS(y1 - y0) + 2 * pad + 1);
    pts[0].x = x0 - left;
    pts[0].y = y0 - top;
    pts[1].x = x1 - left;
    pts[1].y = y1 - top;
    lv_line_set_points(line, pts, 2);
}

static void apply_value(int32_t v10)
{
    /* the ring: each segment lit from its start up to the value */
    for (int i = 0; i < SEG_N; i++) {
        seg_t *sg = &g.seg[i];
        int32_t a0 = 0, a1 = 0;
        if (g.mode == MODE_OK && v10 > sg->lo * 10) {
            a0 = angle_of(sg->lo * 10);
            a1 = angle_of(LV_MIN(v10, sg->hi * 10));
        }
        if (a1 <= a0) {
            a0 = a1 = 0;
        }
        if (a0 != sg->lit_a0 || a1 != sg->lit_a1) {
            sg->lit_a0 = a0;
            sg->lit_a1 = a1;
            for (int k = 0; k < LIT_N; k++) {
                arc_span(sg->lit[k], a0, a1);
            }
        }
    }

    if (g.needle_shown) {
        int32_t c, sn;
        trig10(angle10_of(v10), &c, &sn);
        needle_place(g.needle_glow, g.pts_glow, c, sn, g.needle_glow_w);
        needle_place(g.needle, g.pts_core, c, sn, g.needle_glow_w / 2);
    }
}

static void anim_cb(void *var, int32_t v)
{
    (void)var;
    g.cur10 = v;
    apply_value(v);
}

static void animate_to(int32_t target10)
{
    lv_anim_delete(&g.cur10, anim_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, &g.cur10);
    lv_anim_set_exec_cb(&a, anim_cb);
    lv_anim_set_values(&a, g.cur10, target10);
    lv_anim_set_duration(&a, ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

/* ------------------------------------------------------------------ colours per state */

static void apply_colors(void)
{
    const bool ok = g.mode == MODE_OK;
    static const cooler_band_t seg_band[SEG_N] = { BAND_COOL, BAND_NORMAL, BAND_HOT, BAND_TOO_HOT };

    for (int i = 0; i < SEG_N; i++) {
        lv_obj_set_style_arc_color(g.seg[i].dim, ok ? band_color(seg_band[i]) : COL_GHOST,
                                   LV_PART_MAIN);
        lv_obj_set_style_arc_opa(g.seg[i].dim, ok ? OPA_DIM : LV_OPA_40, LV_PART_MAIN);
    }

    const lv_color_t bc = ok ? band_color(g.band_v) : COL_GHOST;
    lv_obj_set_style_line_color(g.needle, ok ? lv_color_mix(bc, COL_WHITE, 60) : COL_GHOST, 0);
    lv_obj_set_style_line_opa(g.needle, ok ? LV_OPA_COVER : LV_OPA_70, 0);
    lv_obj_set_style_line_color(g.needle_glow, bc, 0);
    if (ok) {
        lv_obj_remove_flag(g.needle_glow, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g.needle_glow, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_set_style_bg_color(g.hub, ok ? lv_color_mix(bc, COL_WHITE, 110) : COL_GHOST, 0);
    lv_obj_set_style_shadow_color(g.hub, bc, 0);
    lv_obj_set_style_shadow_opa(g.hub, ok ? LV_OPA_80 : LV_OPA_TRANSP, 0);

    lv_obj_set_style_text_color(g.num, ok ? UI_COL_TEXT : UI_COL_DIM, 0);
    lv_obj_set_style_text_color(g.band, bc, 0);

    if (g.face != NULL) {
        if (ok) {
            lv_obj_set_style_image_recolor(g.face, bc, 0);
            lv_obj_remove_flag(g.face, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g.face, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ------------------------------------------------------------------ create */

static lv_obj_t *mk_line(lv_obj_t *parent, int32_t width, lv_opa_t opa)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_set_style_line_opa(l, opa, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

/*
 * Call exactly once. The state is a single static struct that is cleared here; a
 * second call would leak face_buf, the breath timer and every widget.
 */
void gauge_create(lv_obj_t *parent, const cooler_cfg_t *cfg)
{
    lv_display_t *d = lv_obj_get_display(parent);
    const int32_t w = lv_display_get_horizontal_resolution(d);
    const int32_t h = lv_display_get_vertical_resolution(d);

    memset(&g, 0, sizeof g);
    g.s  = w < h ? w : h;
    g.cx = w / 2;
    g.cy = h / 2;
    g.rw = g.s / 26;                        /* ring width: ~28 px at 720 */
    g.rc = g.s * 40 / 100;                  /* centre line, glow stays inside the mask */
    g.needle_r0 = 0;
    g.needle_r1 = g.rc - g.rw / 2 - g.s / 90;
    g.needle_glow_w = g.s / 55;
    g.gmax = cfg->gauge_max > 0 ? cfg->gauge_max : 1;
    g.cool_max = cfg->cool_max;
    g.hot_min = cfg->hot_min;
    g.too_hot_min = cfg->too_hot_min;
    g.mode = MODE_INIT;

    lv_obj_set_style_bg_color(parent, UI_COL_FACE, 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    face_create(parent);

    /* HOT halo: a wide soft yellow band over the whole ring, opacity breathes */
    g.breath = mk_arc(parent, g.rc, g.rw * 2, UI_COL_HOT, LV_OPA_TRANSP);
    lv_obj_add_flag(g.breath, LV_OBJ_FLAG_HIDDEN);
    g.breath_tmr = lv_timer_create(breath_tick, BREATH_TICK_MS, NULL);
    lv_timer_pause(g.breath_tmr);

    /* ring: all dim spans, then each glow layer across all segments, so a glow
     * never paints over a neighbour's bright arc */
    const lv_color_t cols[SEG_N] = { UI_COL_COOL, UI_COL_NORMAL, UI_COL_HOT, UI_COL_TOO_HOT };
    for (int i = 0; i < SEG_N; i++) {
        g.seg[i].dim = mk_arc(parent, g.rc, g.rw, cols[i], OPA_DIM);
    }
    for (int i = 0; i < SEG_N; i++) {
        g.seg[i].lit[0] = mk_arc(parent, g.rc, g.rw * 28 / 10, cols[i], OPA_GLOW_WIDE);
    }
    for (int i = 0; i < SEG_N; i++) {
        g.seg[i].lit[1] = mk_arc(parent, g.rc, g.rw * 16 / 10, cols[i], OPA_GLOW_NEAR);
    }
    for (int i = 0; i < SEG_N; i++) {
        g.seg[i].lit[2] = mk_arc(parent, g.rc, g.rw, cols[i], LV_OPA_COVER);
    }
    const int32_t edge_w = LV_MAX(2, g.rw / 7);
    for (int i = 0; i < SEG_N; i++) {
        /* a thin white-hot line just inside the bright arc's inner edge */
        g.seg[i].lit[3] = mk_arc(parent, g.rc - g.rw / 2 + edge_w / 2 + 1, edge_w,
                                 lv_color_mix(COL_WHITE, cols[i], 190), OPA_EDGE);
    }
    for (int i = 0; i < SEG_N; i++) {
        for (int k = 0; k < LIT_N; k++) {
            lv_obj_add_flag(g.seg[i].lit[k], LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* ticks and labels inside the ring */
    g.scale = lv_scale_create(parent);
    lv_obj_remove_style_all(g.scale);
    lv_obj_remove_flag(g.scale, LV_OBJ_FLAG_CLICKABLE);
    const int32_t sr = g.rc - g.rw / 2 - g.s / 70;
    lv_obj_set_size(g.scale, 2 * sr, 2 * sr);
    lv_obj_set_pos(g.scale, g.cx - sr, g.cy - sr);
    lv_scale_set_mode(g.scale, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_rotation(g.scale, RING_START_DEG);
    lv_scale_set_label_show(g.scale, true);
    lv_obj_set_style_arc_width(g.scale, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(g.scale, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_length(g.scale, g.s / 32, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(g.scale, LV_MAX(2, g.s / 200), LV_PART_INDICATOR);
    lv_obj_set_style_line_color(g.scale, COL_WHITE, LV_PART_INDICATOR);
    lv_obj_set_style_line_opa(g.scale, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(g.scale, COL_WHITE, LV_PART_INDICATOR);
    lv_obj_set_style_text_font(g.scale, &lv_font_montserrat_24, LV_PART_INDICATOR);
    lv_obj_set_style_pad_radial(g.scale, g.s / 80, LV_PART_INDICATOR);
    lv_obj_set_style_length(g.scale, g.s / 65, LV_PART_ITEMS);
    lv_obj_set_style_line_width(g.scale, LV_MAX(1, g.s / 360), LV_PART_ITEMS);
    lv_obj_set_style_line_color(g.scale, COL_WHITE, LV_PART_ITEMS);
    lv_obj_set_style_line_opa(g.scale, LV_OPA_50, LV_PART_ITEMS);

    /* needle and hub */
    g.needle_glow = mk_line(parent, g.needle_glow_w, LV_OPA_40);
    g.needle = mk_line(parent, LV_MAX(3, g.s / 160), LV_OPA_COVER);
    g.hub = lv_obj_create(parent);
    lv_obj_remove_style_all(g.hub);
    lv_obj_remove_flag(g.hub, LV_OBJ_FLAG_CLICKABLE);
    const int32_t hub_d = g.s / 24;
    lv_obj_set_size(g.hub, hub_d, hub_d);
    lv_obj_set_pos(g.hub, g.cx - hub_d / 2, g.cy - hub_d / 2);
    lv_obj_set_style_radius(g.hub, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g.hub, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(g.hub, hub_d, 0);
    lv_obj_set_style_shadow_spread(g.hub, hub_d / 8, 0);

    /* centre text, below the hub: number + unit side by side, band name under it */
    g.num_box = lv_obj_create(parent);
    lv_obj_remove_style_all(g.num_box);
    lv_obj_remove_flag(g.num_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(g.num_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g.num_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g.num_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(g.num_box, g.s / 120, 0);
    lv_obj_align(g.num_box, LV_ALIGN_CENTER, 0, g.s * 115 / 1000);

    g.num = lv_label_create(g.num_box);
    lv_obj_set_style_text_font(g.num, &font_cooler_digits_180, 0);
    lv_obj_set_style_text_color(g.num, UI_COL_DIM, 0);
    lv_label_set_text(g.num, "--");
    snprintf(g.num_txt, sizeof g.num_txt, "--");

    g.unit = lv_label_create(g.num_box);
    lv_obj_set_style_text_font(g.unit, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(g.unit, UI_COL_DIM, 0);
    lv_obj_set_style_pad_top(g.unit, g.s / 80, 0);
    lv_label_set_text(g.unit, "\xC2\xB0" "C");

    g.band = lv_label_create(parent);
    lv_obj_set_style_text_font(g.band, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_letter_space(g.band, g.s / 180, 0);
    lv_label_set_text(g.band, "");
    lv_obj_align(g.band, LV_ALIGN_CENTER, 0, g.s * 230 / 1000);

    segments_layout();
    scale_layout();
}

/* ------------------------------------------------------------------ update */

void gauge_update(const ui_model_t *m)
{
    const cooler_cfg_t *cfg = m->cfg;
    const cooler_status_t *st = m->st;
    const bool ok = st->have_valid && st->src == SRC_OK;

    /* live configuration */
    const int16_t gmax = cfg->gauge_max > 0 ? cfg->gauge_max : 1;
    if (gmax != g.gmax || cfg->cool_max != g.cool_max || cfg->hot_min != g.hot_min ||
        cfg->too_hot_min != g.too_hot_min) {
        const bool scale_changed = gmax != g.gmax;
        g.gmax = gmax;
        g.cool_max = cfg->cool_max;
        g.hot_min = cfg->hot_min;
        g.too_hot_min = cfg->too_hot_min;
        segments_layout();
        if (scale_changed) {
            scale_layout();
        }
        apply_value(g.cur10);
    }

    /* state: colours only change on a mode or band switch */
    const gauge_mode_t mode = ok ? MODE_OK : MODE_NO_DATA;
    if (mode != g.mode || (ok && st->band != g.band_v)) {
        const bool mode_changed = mode != g.mode;
        g.mode = mode;
        g.band_v = st->band;
        apply_colors();
        if (mode_changed) {
            for (int i = 0; i < SEG_N; i++) {
                g.seg[i].lit_a0 = g.seg[i].lit_a1 = -1;
            }
            apply_value(g.cur10);
        }
    }

    /*
     * Needle: shown once a valid value was ever seen, then kept as a grey ghost
     * when data is lost. Showing no needle before the first valid sample is
     * intentional: there is no value to point at, and parking it at 0 would read
     * as a real 0 C.
     */
    if (st->have_valid && !g.needle_shown) {
        g.needle_shown = true;
        lv_obj_remove_flag(g.needle, LV_OBJ_FLAG_HIDDEN);
        if (ok) {
            lv_obj_remove_flag(g.needle_glow, LV_OBJ_FLAG_HIDDEN);
        }
        apply_value(g.cur10);
    }

    if (st->have_valid) {
        const int32_t t10 = (int32_t)st->motor_c * 10;
        if (!g.have_target || t10 != g.target10) {
            g.have_target = true;
            g.target10 = t10;
            animate_to(t10);
        }
    }

    breath_enable(ok && st->band == BAND_HOT);

    char buf[8];
    if (ok) {
        snprintf(buf, sizeof buf, "%d", (int)st->motor_c);
    } else {
        snprintf(buf, sizeof buf, "--");
    }
    set_text(g.num, g.num_txt, sizeof g.num_txt, buf);
    set_text(g.band, g.band_txt, sizeof g.band_txt, ok ? band_name(st->band) : "");
}
