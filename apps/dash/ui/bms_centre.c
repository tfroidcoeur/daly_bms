/*
 * The BMS centre column, inside the battery. See bms_centre.h.
 *
 * The body holds, over the battery's fill: the title and view dots (always),
 * then one of three groups - the main view (SoC, current arc, V/W, extras), the
 * pack's cells, or the bank's three packs - and the warnings band, shown only while
 * there is a warning or alarm. Everything is placed in fractions of the body's
 * content height, so the column scales with the centre rect.
 */
#include "bms_centre.h"

#include <stdio.h>
#include <string.h>

#include "bms_battery.h"
#include "ui.h"          /* UI_GAUGE_MAX_A, UI_CELL_*_MV, ui_fmt_* */
#include "ui_theme.h"
#include "warnings.h"

LV_FONT_DECLARE(font_cooler_digits_180)

#define COL_DIVIDER   lv_color_hex(0xD8DEE6)    /* the battery's outline */
#define EX_COLS       3
#define WARN_LINES    2

typedef struct {
    lv_obj_t *root, *fill, *name, *state, *soc, *volts, *amps, *spread, *off;
} bank_seg_t;

struct bms_centre {
    bms_battery_t *bat;
    lv_obj_t *body;
    int32_t w, h;              /* body content size */

    lv_obj_t *title, *dots[DASH_VIEW_COUNT];

    /* main view */
    lv_obj_t *main, *soc_row, *soc_num, *soc_pct, *arc, *amps, *amps_cap, *volts, *watts;
    lv_obj_t *ex_cap[EX_COLS], *ex_val[EX_COLS], *mos_dsg;

    /* pack detail */
    lv_obj_t *cells, *ci_cap[EX_COLS], *ci_val[EX_COLS], *plot, *temps;
    uint8_t  n_cells;
    bool     cells_valid;
    uint16_t cell_mv[BMS_MAX_CELLS];
    uint64_t balance;

    /* bank detail */
    lv_obj_t *bank;
    bank_seg_t seg[BMS_PACK_COUNT];
    lv_obj_t *div[BMS_PACK_COUNT - 1];

    lv_obj_t *warn, *warn_l[WARN_LINES];
};

/* ------------------------------------------------------------------ helpers */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *caption(lv_obj_t *parent)
{
    lv_obj_t *l = label(parent, &lv_font_montserrat_14, UI_COL_DIM);
    lv_obj_set_style_text_letter_space(l, 2, 0);
    return l;
}

static void set_text(lv_obj_t *l, const char *txt)
{
    if (strcmp(lv_label_get_text(l), txt) != 0) {
        lv_label_set_text(l, txt);
    }
}

static void set_color(lv_obj_t *l, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_text_color(l, 0), c)) {
        lv_obj_set_style_text_color(l, c, 0);
    }
}

/* Local-style setters always invalidate: only touch what changed. */
static void set_bg_color(lv_obj_t *o, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_bg_color(o, 0), c)) {
        lv_obj_set_style_bg_color(o, c, 0);
    }
}

static void set_bg_opa(lv_obj_t *o, lv_opa_t opa)
{
    if (lv_obj_get_style_bg_opa(o, 0) != opa) {
        lv_obj_set_style_bg_opa(o, opa, 0);
    }
}

static void set_border_color(lv_obj_t *o, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_border_color(o, 0), c)) {
        lv_obj_set_style_border_color(o, c, 0);
    }
}

static void align(lv_obj_t *o, lv_align_t a, int32_t x, int32_t y)
{
    if (lv_obj_get_style_align(o, 0) != a || lv_obj_get_style_x(o, 0) != x ||
        lv_obj_get_style_y(o, 0) != y) {
        lv_obj_align(o, a, x, y);
    }
}

static void show(lv_obj_t *o, bool on)
{
    if (on == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        if (on) {
            lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static lv_color_t soc_color(int soc_x10)
{
    return soc_x10 < 200 ? UI_COL_TOO_HOT : soc_x10 < 400 ? UI_COL_HOT : UI_COL_NORMAL;
}

static void fmt_cell_v(char *buf, size_t n, uint16_t mv)
{
    snprintf(buf, n, "%u.%03u V", mv / 1000u, mv % 1000u);
}

/* Caption over value, centred on x (from the middle of the parent). */
static void column(lv_obj_t *parent, int32_t x, int32_t y, const lv_font_t *font,
                   lv_obj_t **cap, lv_obj_t **val)
{
    *cap = caption(parent);
    lv_obj_align(*cap, LV_ALIGN_TOP_MID, x, y);
    *val = label(parent, font, UI_COL_TEXT);
    lv_obj_align(*val, LV_ALIGN_TOP_MID, x, y + 20);
}

/* ------------------------------------------------------------------ create: main view */

static void main_create(bms_centre_t *c)
{
    const int32_t w = c->w, h = c->h;
    c->main = plain(c->body);
    lv_obj_set_size(c->main, w, h);

    /* SoC: the gauges' digits with a smaller "%" */
    c->soc_row = plain(c->main);
    lv_obj_set_size(c->soc_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c->soc_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c->soc_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(c->soc_row, 6, 0);
    lv_obj_align(c->soc_row, LV_ALIGN_TOP_MID, 0, h * 10 / 100);
    c->soc_num = label(c->soc_row, &font_cooler_digits_180, UI_COL_TEXT);
    c->soc_pct = label(c->soc_row, &lv_font_montserrat_48, UI_COL_TEXT);
    lv_obj_set_style_pad_bottom(c->soc_pct, 14, 0);
    lv_label_set_text(c->soc_pct, "%");

    /* current: a 270 degree arc open at the bottom, magnitude only */
    const int32_t as = h * 31 / 100;
    const int32_t aw = LV_MAX(8, as / 13);
    c->arc = lv_arc_create(c->main);
    lv_obj_remove_style_all(c->arc);
    lv_obj_remove_flag(c->arc, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(c->arc, as, as);
    lv_obj_align(c->arc, LV_ALIGN_TOP_MID, 0, h * 32 / 100);
    lv_arc_set_rotation(c->arc, 135);
    lv_arc_set_bg_angles(c->arc, 0, 270);
    lv_arc_set_range(c->arc, 0, UI_GAUGE_MAX_A * 10);
    lv_arc_set_value(c->arc, 0);
    lv_obj_set_style_arc_width(c->arc, aw, LV_PART_MAIN);
    lv_obj_set_style_arc_color(c->arc, UI_COL_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(c->arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(c->arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(c->arc, aw, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(c->arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(c->arc, true, LV_PART_INDICATOR);

    c->amps = label(c->arc, &lv_font_montserrat_32, UI_COL_TEXT);
    lv_obj_align(c->amps, LV_ALIGN_CENTER, 0, -6);
    c->amps_cap = caption(c->arc);
    lv_obj_align(c->amps_cap, LV_ALIGN_CENTER, 0, 30);

    /* V and W */
    c->volts = label(c->main, &lv_font_montserrat_28, UI_COL_TEXT);
    lv_obj_align(c->volts, LV_ALIGN_TOP_MID, -w / 4, h * 655 / 1000);
    c->watts = label(c->main, &lv_font_montserrat_28, UI_COL_TEXT);
    lv_obj_align(c->watts, LV_ALIGN_TOP_MID, w / 4, h * 655 / 1000);

    /* extras: spread, temperatures, MOS (bank: online count, worst spread) */
    const int32_t ey = h * 73 / 100;
    for (int i = 0; i < EX_COLS; i++) {
        column(c->main, (i - 1) * w / 3, ey, &lv_font_montserrat_20, &c->ex_cap[i], &c->ex_val[i]);
    }
    c->mos_dsg = label(c->main, &lv_font_montserrat_20, UI_COL_TEXT);
    lv_label_set_text(c->mos_dsg, "DSG");
    lv_label_set_text(c->ex_val[2], "CHG");
    lv_obj_align(c->ex_val[2], LV_ALIGN_TOP_MID, w / 3 - 28, ey + 20);
    lv_obj_align(c->mos_dsg, LV_ALIGN_TOP_MID, w / 3 + 28, ey + 20);
    lv_label_set_text(c->ex_cap[2], "MOS");
}

/* ------------------------------------------------------------------ create: pack detail */

#define PLOT_NUM_H 18    /* the cell numbers under the bars */

static int32_t plot_dot_d(const lv_area_t *plot, int n)
{
    return LV_MAX(6, lv_area_get_width(plot) / n / 3);
}

void bms_centre_cell_bar(const lv_area_t *plot, int n, int i, lv_area_t *bar)
{
    const int32_t W = lv_area_get_width(plot);
    const int32_t pitch = W / n;
    const int32_t bwid = LV_MAX(2, pitch * 7 / 10);
    bar->x1 = plot->x1 + (W - pitch * n) / 2 + (pitch - bwid) / 2 + i * pitch;
    bar->x2 = bar->x1 + bwid - 1;
    bar->y1 = plot->y1;
    bar->y2 = plot->y2 - PLOT_NUM_H - plot_dot_d(plot, n) - 8;
}

static void plot_draw_cb(lv_event_t *e)
{
    const bms_centre_t *c = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_current_target(e), &a);
    const int n = c->n_cells;
    if (n == 0) {
        return;
    }

    int imin = 0, imax = 0;
    for (int i = 1; i < n; i++) {
        if (c->cell_mv[i] < c->cell_mv[imin]) imin = i;
        if (c->cell_mv[i] > c->cell_mv[imax]) imax = i;
    }
    const bool flat = c->cell_mv[imin] == c->cell_mv[imax];

    const int32_t num_h = PLOT_NUM_H, dot_d = plot_dot_d(&a, n);
    lv_area_t first;
    bms_centre_cell_bar(&a, n, 0, &first);
    const int32_t bar_top = first.y1, bar_bot = first.y2;
    const int32_t bh = bar_bot - bar_top;
    const int32_t pitch = lv_area_get_width(&a) / n;
    const int32_t bwid = lv_area_get_width(&first);
    const int32_t x0 = first.x1;

    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.radius = LV_MIN(4, bwid / 3);

    lv_draw_label_dsc_t t;
    lv_draw_label_dsc_init(&t);
    t.font = &lv_font_montserrat_12;
    t.color = UI_COL_DIM;
    t.align = LV_TEXT_ALIGN_CENTER;

    for (int i = 0; i < n; i++) {
        const int32_t x = x0 + i * pitch;
        lv_area_t bar = { x, bar_top, x + bwid - 1, bar_bot };
        r.bg_color = UI_COL_TRACK;
        r.bg_opa = LV_OPA_COVER;
        lv_draw_rect(layer, &r, &bar);

        int32_t mv = c->cell_mv[i];
        mv = LV_CLAMP(UI_CELL_MIN_MV, mv, UI_CELL_MAX_MV);
        const int32_t vh = LV_MAX(2, (mv - UI_CELL_MIN_MV) * bh / (UI_CELL_MAX_MV - UI_CELL_MIN_MV));
        bar.y1 = bar_bot - vh + 1;
        r.bg_color = flat ? UI_COL_NORMAL : i == imin ? UI_COL_COOL : i == imax ? UI_COL_HOT
                                                                                  : UI_COL_NORMAL;
        lv_draw_rect(layer, &r, &bar);

        if (c->balance & (1ull << i)) {
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            d.radius = LV_RADIUS_CIRCLE;
            d.bg_color = UI_COL_HOT;
            d.bg_opa = LV_OPA_COVER;
            const int32_t cx = x + bwid / 2;
            lv_area_t dot = { cx - dot_d / 2, bar_bot + 5, cx - dot_d / 2 + dot_d - 1,
                              bar_bot + 5 + dot_d - 1 };
            lv_draw_rect(layer, &d, &dot);
        }

        /* numbers: min and max in their colours, else 1 and every 4th clear of them */
        const bool mark = !flat && (i == imin || i == imax);
        const bool near = !flat && (LV_ABS(i - imin) < 2 || LV_ABS(i - imax) < 2);
        if (mark || (!near && (i == 0 || (i + 1) % 4 == 0))) {
            char num[4];
            snprintf(num, sizeof num, "%d", i + 1);
            t.color = mark ? (i == imin ? UI_COL_COOL : UI_COL_HOT) : UI_COL_DIM;
            t.text = num;
            t.text_local = 1;
            const int32_t cx = x + bwid / 2;
            lv_area_t ta = { cx - 12, a.y2 - num_h + 2, cx + 12, a.y2 };
            lv_draw_label(layer, &t, &ta);
        }
    }
}

static void cells_create(bms_centre_t *c)
{
    const int32_t w = c->w, h = c->h;
    c->cells = plain(c->body);
    lv_obj_set_size(c->cells, w, h);

    const int32_t iy = h * 11 / 100;
    for (int i = 0; i < EX_COLS; i++) {
        column(c->cells, (i - 1) * w / 3, iy, &lv_font_montserrat_20, &c->ci_cap[i], &c->ci_val[i]);
    }
    set_color(c->ci_val[0], UI_COL_COOL);
    set_color(c->ci_val[1], UI_COL_HOT);

    c->plot = plain(c->cells);
    lv_obj_set_size(c->plot, w - 24, h * 66 / 100);
    lv_obj_align(c->plot, LV_ALIGN_TOP_MID, 0, h * 21 / 100);
    lv_obj_add_event_cb(c->plot, plot_draw_cb, LV_EVENT_DRAW_MAIN, c);

    c->temps = label(c->cells, &lv_font_montserrat_16, UI_COL_TEXT);
    lv_obj_set_width(c->temps, w - 40);
    lv_label_set_long_mode(c->temps, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(c->temps, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(c->temps, 4, 0);
    lv_obj_align(c->temps, LV_ALIGN_TOP_MID, 0, h * 89 / 100);
}

/* ------------------------------------------------------------------ create: bank detail */

static void bank_create(bms_centre_t *c, int32_t inner_radius, int32_t pad, int32_t bw)
{
    const int32_t w = c->w, h = c->h;
    c->bank = plain(c->body);
    lv_obj_set_size(c->bank, w, h);
    lv_obj_set_style_radius(c->bank, inner_radius, 0);
    lv_obj_set_style_clip_corner(c->bank, true, 0);

    const int32_t top = h * 12 / 100;
    const int32_t sh = (h - top) / BMS_PACK_COUNT;
    for (int i = 0; i < BMS_PACK_COUNT; i++) {
        bank_seg_t *s = &c->seg[i];
        s->root = plain(c->bank);
        lv_obj_set_size(s->root, w, i == BMS_PACK_COUNT - 1 ? h - top - 2 * sh : sh);
        lv_obj_set_pos(s->root, 0, top + i * sh);

        s->fill = plain(s->root);
        lv_obj_set_width(s->fill, w);
        lv_obj_set_style_bg_opa(s->fill, (lv_opa_t)100, 0);
        lv_obj_set_style_border_side(s->fill, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(s->fill, 2, 0);

        s->name = caption(s->root);
        lv_obj_set_style_text_font(s->name, &lv_font_montserrat_20, 0);
        lv_obj_align(s->name, LV_ALIGN_TOP_LEFT, 18, 16);
        char name[8];
        snprintf(name, sizeof name, "PACK %d", i + 1);
        lv_label_set_text(s->name, name);

        s->soc = label(s->root, &lv_font_montserrat_48, UI_COL_TEXT);
        lv_obj_align(s->soc, LV_ALIGN_TOP_LEFT, 16, 44);
        s->state = caption(s->root);
        lv_obj_align(s->state, LV_ALIGN_TOP_LEFT, 18, 104);

        s->volts = label(s->root, &lv_font_montserrat_24, UI_COL_TEXT);
        lv_obj_align(s->volts, LV_ALIGN_TOP_RIGHT, -18, 18);
        s->amps = label(s->root, &lv_font_montserrat_24, UI_COL_TEXT);
        lv_obj_align(s->amps, LV_ALIGN_TOP_RIGHT, -18, 56);
        s->spread = label(s->root, &lv_font_montserrat_16, UI_COL_DIM);
        lv_obj_align(s->spread, LV_ALIGN_TOP_RIGHT, -18, 100);

        s->off = label(s->root, &lv_font_montserrat_28, UI_COL_DIM);
        lv_obj_set_style_text_letter_space(s->off, 3, 0);
        lv_label_set_text(s->off, "OFFLINE");
        lv_obj_align(s->off, LV_ALIGN_CENTER, 0, 10);
    }

    /* the separators reach into the outline, like the walls of the cells */
    for (int i = 1; i < BMS_PACK_COUNT; i++) {
        lv_obj_t *div = plain(c->body);
        lv_obj_set_size(div, w + 2 * pad, bw);
        lv_obj_set_pos(div, -pad, top + i * sh - bw / 2);
        lv_obj_set_style_bg_color(div, COL_DIVIDER, 0);
        lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
        c->div[i - 1] = div;
    }
}

/* ------------------------------------------------------------------ create */

bms_centre_t *bms_centre_create(lv_obj_t *parent)
{
    bms_centre_t *c = lv_malloc_zeroed(sizeof *c);
    if (c == NULL) {
        return NULL;
    }
    c->bat = bms_battery_create(parent);
    if (c->bat == NULL) {
        lv_free(c);
        return NULL;
    }
    c->body = bms_battery_body(c->bat);
    lv_obj_update_layout(c->body);
    c->w = lv_obj_get_content_width(c->body);
    c->h = lv_obj_get_content_height(c->body);

    const int32_t bw = lv_obj_get_style_border_width(c->body, 0);
    const int32_t pad = lv_obj_get_style_pad_top(c->body, 0);
    const int32_t inner_r = LV_MAX(0, lv_obj_get_style_radius(c->body, 0) - bw - pad);

    main_create(c);
    cells_create(c);
    bank_create(c, inner_r, pad, bw);

    /* title and view dots, over every view */
    c->title = label(c->body, &lv_font_montserrat_28, UI_COL_TEXT);
    lv_obj_set_style_text_letter_space(c->title, 4, 0);
    lv_obj_align(c->title, LV_ALIGN_TOP_MID, 0, c->h * 1 / 100);
    for (int i = 0; i < DASH_VIEW_COUNT; i++) {
        lv_obj_t *d = plain(c->body);
        lv_obj_set_size(d, 9, 9);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_align(d, LV_ALIGN_TOP_MID, (i * 2 - (DASH_VIEW_COUNT - 1)) * 10, c->h * 7 / 100);
        c->dots[i] = d;
    }

    /* warnings band, floating at the bottom of the body */
    c->warn = plain(c->body);
    lv_obj_set_size(c->warn, c->w - 2 * 10, 2 * 20 + 14);
    lv_obj_align(c->warn, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_radius(c->warn, 12, 0);
    lv_obj_set_style_bg_opa(c->warn, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(c->warn, 12, 0);
    for (int i = 0; i < WARN_LINES; i++) {
        lv_obj_t *l = label(c->warn, &lv_font_montserrat_16, UI_COL_TEXT);
        lv_obj_set_width(l, lv_pct(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 7 + i * 20);
        c->warn_l[i] = l;
    }
    return c;
}

/* ------------------------------------------------------------------ update */

static const char *charge_caption(uint8_t state)
{
    return state == 1 ? "CHARGING" : state == 2 ? "DISCHARGING" : "IDLE";
}

static void main_update(bms_centre_t *c, const dash_state_t *d, int pack)
{
    char buf[48];
    int32_t ma, mv, watts;
    uint8_t cs;
    bool soc_ok;
    int soc;
    if (pack < 0) {
        const bms_summary_t s = bms_model_summary(&d->bms);
        ma = s.total_ma;
        mv = s.bank_mv;
        watts = bms_summary_watts(&s);
        cs = s.charge_state;
        soc = s.mean_soc_pct_x10;
        soc_ok = true;
    } else {
        const bms_pack_t *p = &d->bms.pack[pack];
        ma = p->pack_ma;
        mv = p->pack_mv;
        watts = bms_pack_watts(p);
        cs = p->charge_state;
        soc = p->soc_pct_x10;
        soc_ok = p->soc_valid;
    }

    if (soc_ok) {
        snprintf(buf, sizeof buf, "%d", soc / 10);
    } else {
        snprintf(buf, sizeof buf, "--");
    }
    set_text(c->soc_num, buf);

    const int32_t da = LV_MIN(LV_ABS(ma) / 100, UI_GAUGE_MAX_A * 10);
    if (lv_arc_get_value(c->arc) != da) {
        lv_arc_set_value(c->arc, (int32_t)da);
    }
    const lv_color_t ac = cs == 1 ? UI_COL_COOL : cs == 2 ? UI_COL_HOT : UI_COL_DIM;
    if (!lv_color_eq(lv_obj_get_style_arc_color(c->arc, LV_PART_INDICATOR), ac)) {
        lv_obj_set_style_arc_color(c->arc, ac, LV_PART_INDICATOR);
    }
    ui_fmt_amps(buf, sizeof buf, ma);
    set_text(c->amps, buf);
    set_text(c->amps_cap, charge_caption(cs));
    set_color(c->amps_cap, ac);

    ui_fmt_volts(buf, sizeof buf, mv);
    set_text(c->volts, buf);
    ui_fmt_watts(buf, sizeof buf, watts);
    set_text(c->watts, buf);

    const int32_t w = c->w, ey = c->h * 73 / 100;
    if (pack < 0) {
        const bms_summary_t s = bms_model_summary(&d->bms);
        align(c->ex_cap[0], LV_ALIGN_TOP_MID, -w / 4, ey);
        align(c->ex_val[0], LV_ALIGN_TOP_MID, -w / 4, ey + 20);
        align(c->ex_cap[1], LV_ALIGN_TOP_MID, w / 4, ey);
        align(c->ex_val[1], LV_ALIGN_TOP_MID, w / 4, ey + 20);
        set_text(c->ex_cap[0], "ONLINE");
        snprintf(buf, sizeof buf, "%u / %d", s.online_count, BMS_PACK_COUNT);
        set_text(c->ex_val[0], buf);
        set_color(c->ex_val[0], s.online_count == BMS_PACK_COUNT ? UI_COL_TEXT : UI_COL_HOT);
        set_text(c->ex_cap[1], "WORST SPREAD");
        snprintf(buf, sizeof buf, "%u mV", s.worst_cell_delta_mv);
        set_text(c->ex_val[1], buf);
        show(c->ex_cap[2], false);
        show(c->ex_val[2], false);
        show(c->mos_dsg, false);
        return;
    }

    const bms_pack_t *p = &d->bms.pack[pack];
    for (int i = 0; i < 2; i++) {
        align(c->ex_cap[i], LV_ALIGN_TOP_MID, (i - 1) * w / 3, ey);
        align(c->ex_val[i], LV_ALIGN_TOP_MID, (i - 1) * w / 3, ey + 20);
    }
    set_text(c->ex_cap[0], "SPREAD");
    if (p->cell_max_mv > 0) {
        snprintf(buf, sizeof buf, "%u mV", bms_pack_cell_delta_mv(p));
    } else {
        snprintf(buf, sizeof buf, "--");
    }
    set_text(c->ex_val[0], buf);
    set_color(c->ex_val[0], UI_COL_TEXT);
    set_text(c->ex_cap[1], "TEMP");
    if (p->temp_minmax_valid) {
        snprintf(buf, sizeof buf, "%d / %d \xC2\xB0" "C", p->temp_min_c, p->temp_max_c);
    } else {
        snprintf(buf, sizeof buf, "--");
    }
    set_text(c->ex_val[1], buf);
    show(c->ex_cap[2], true);
    show(c->ex_val[2], true);
    show(c->mos_dsg, true);
    set_color(c->ex_val[2], p->chg_mos ? UI_COL_NORMAL : UI_COL_TOO_HOT);
    set_color(c->mos_dsg, p->dsg_mos ? UI_COL_NORMAL : UI_COL_TOO_HOT);
}

static void cells_update(bms_centre_t *c, const bms_pack_t *p)
{
    char buf[96];
    const uint8_t n = p->cells_valid ? LV_MIN(p->cell_count, BMS_MAX_CELLS) : 0;

    int imin = 0, imax = 0;
    for (int i = 1; i < n; i++) {
        if (p->cell_mv[i] < p->cell_mv[imin]) imin = i;
        if (p->cell_mv[i] > p->cell_mv[imax]) imax = i;
    }
    if (n > 0) {
        snprintf(buf, sizeof buf, "MIN  #%d", imin + 1);
        set_text(c->ci_cap[0], buf);
        fmt_cell_v(buf, sizeof buf, p->cell_mv[imin]);
        set_text(c->ci_val[0], buf);
        snprintf(buf, sizeof buf, "MAX  #%d", imax + 1);
        set_text(c->ci_cap[1], buf);
        fmt_cell_v(buf, sizeof buf, p->cell_mv[imax]);
        set_text(c->ci_val[1], buf);
        set_text(c->ci_cap[2], "SPREAD");
        snprintf(buf, sizeof buf, "%u mV", (unsigned)(p->cell_mv[imax] - p->cell_mv[imin]));
        set_text(c->ci_val[2], buf);
    } else {
        set_text(c->ci_cap[0], "MIN");
        set_text(c->ci_val[0], "--");
        set_text(c->ci_cap[1], "MAX");
        set_text(c->ci_val[1], "--");
        set_text(c->ci_cap[2], "SPREAD");
        set_text(c->ci_val[2], "--");
    }

    if (n != c->n_cells || p->balance_bits != c->balance ||
        memcmp(c->cell_mv, p->cell_mv, n * sizeof c->cell_mv[0]) != 0) {
        c->n_cells = n;
        c->balance = p->balance_bits;
        memcpy(c->cell_mv, p->cell_mv, n * sizeof c->cell_mv[0]);
        lv_obj_invalidate(c->plot);
    }

    size_t len = 0;
    buf[0] = '\0';
    if (p->temps_valid && p->temp_count > 0) {
        const int nt = LV_MIN(p->temp_count, BMS_MAX_TEMPS);
        for (int i = 0; i < nt && len < sizeof buf; i++) {
            len += (size_t)snprintf(buf + len, sizeof buf - len, "%sT%d %d\xC2\xB0", i ? "   " : "",
                                    i + 1, p->temp_c[i]);
        }
    } else {
        snprintf(buf, sizeof buf, "NO TEMPERATURES");
    }
    set_text(c->temps, buf);
}

static void bank_update(bms_centre_t *c, const dash_state_t *d)
{
    char buf[32];
    for (int i = 0; i < BMS_PACK_COUNT; i++) {
        const bms_pack_t *p = &d->bms.pack[i];
        bank_seg_t *s = &c->seg[i];
        const bool on = p->online;
        show(s->off, !on);
        show(s->soc, on);
        show(s->state, on);
        show(s->volts, on);
        show(s->amps, on);
        show(s->spread, on);
        set_color(s->name, on ? UI_COL_TEXT : UI_COL_DIM);

        const int soc = p->soc_valid ? p->soc_pct_x10 : 0;
        const int32_t sh = lv_obj_get_height(s->root);
        const int32_t fh = on && p->soc_valid ? (sh * soc + 500) / 1000 : 0;
        if (lv_obj_get_height(s->fill) != fh) {
            lv_obj_set_height(s->fill, fh);
            lv_obj_set_y(s->fill, sh - fh);
        }
        const lv_color_t col = soc_color(soc);
        set_bg_color(s->fill, col);
        set_border_color(s->fill, col);
        show(s->fill, fh > 0);
        if (!on) {
            continue;
        }

        if (p->soc_valid) {
            snprintf(buf, sizeof buf, "%u%%", p->soc_pct_x10 / 10u);
        } else {
            snprintf(buf, sizeof buf, "--");
        }
        set_text(s->soc, buf);
        set_text(s->state, p->charge_state == 1 ? "ONLINE  CHARGING" : "ONLINE");
        set_color(s->state, p->charge_state == 1 ? UI_COL_COOL : UI_COL_NORMAL);
        ui_fmt_volts(buf, sizeof buf, p->pack_mv);
        set_text(s->volts, buf);
        ui_fmt_amps(buf, sizeof buf, p->pack_ma);
        set_text(s->amps, buf);
        if (p->cell_max_mv > 0) {
            snprintf(buf, sizeof buf, "SPREAD %u mV", bms_pack_cell_delta_mv(p));
        } else {
            snprintf(buf, sizeof buf, "SPREAD --");
        }
        set_text(s->spread, buf);
    }
}

/* Fills the band worst first and returns how many warnings and alarms there are. */
static int warn_update(bms_centre_t *c, const dash_state_t *d)
{
    warning_set_t ws;
    warnings_evaluate(&d->bms, &ws);

    /* worst first: alarms, then warnings, each in evaluation order */
    const warning_t *order[WARN_MAX];
    int n = 0;
    for (int lvl = WARN_LEVEL_ALARM; lvl >= WARN_LEVEL_WARN; lvl--) {
        for (int i = 0; i < ws.count; i++) {
            if ((int)ws.item[i].level == lvl) order[n++] = &ws.item[i];
        }
    }

    const bool alarm = warnings_any_alarm(&ws);
    const lv_color_t bg = alarm ? UI_COL_TOO_HOT : lv_color_hex(0x3A2E08);
    set_bg_color(c->warn, bg);
    set_bg_opa(c->warn, alarm ? (lv_opa_t)230 : (lv_opa_t)200);

    char buf[64], line[80];
    for (int i = 0; i < WARN_LINES; i++) {
        if (i < n) {
            warnings_format(order[i], buf, sizeof buf);
            if (i == WARN_LINES - 1 && n > WARN_LINES) {
                snprintf(line, sizeof line, "%s  (+%d)", buf, n - WARN_LINES);
            } else {
                snprintf(line, sizeof line, "%s", buf);
            }
        } else {
            line[0] = '\0';
        }
        set_text(c->warn_l[i], line);
        set_color(c->warn_l[i], alarm || (i < n && order[i]->level == WARN_LEVEL_ALARM)
                                    ? UI_COL_TEXT
                                    : UI_COL_HOT);
    }
    return n;
}

void bms_centre_update(bms_centre_t *c, const dash_state_t *d, uint32_t now_ms)
{
    (void)now_ms;
    char title[16];
    const int pack = d->view == DASH_VIEW_BANK ? -1 : (int)d->view - DASH_VIEW_PACK1;
    if (pack < 0) {
        snprintf(title, sizeof title, "BANK");
    } else {
        snprintf(title, sizeof title, "PACK %d", pack + 1);
    }
    set_text(c->title, title);
    for (int i = 0; i < DASH_VIEW_COUNT; i++) {
        const lv_color_t dc = i == (int)d->view ? UI_COL_TEXT : UI_COL_TRACK;
        set_bg_color(c->dots[i], dc);
    }

    /* what the battery shows */
    bool online;
    int soc = 0;
    bool charging = false;
    if (d->link[DASH_LINK_BMS].bad_version) {
        online = false;
        bms_battery_set_message(c->bat, "LINK VERSION");
    } else if (!d->have_bms) {
        online = false;
        bms_battery_set_message(c->bat, "NO BMS DATA");
    } else if (pack < 0) {
        const bms_summary_t s = bms_model_summary(&d->bms);
        online = s.online_count > 0;
        soc = s.mean_soc_pct_x10;
        charging = s.charge_state == 1;
        bms_battery_set_message(c->bat, NULL);
    } else {
        const bms_pack_t *p = &d->bms.pack[pack];
        online = p->online;
        soc = p->soc_valid ? p->soc_pct_x10 : 0;
        charging = p->charge_state == 1;
        bms_battery_set_message(c->bat, NULL);
    }
    const bool bank_detail = online && d->bms_detail && pack < 0;
    const bool cell_detail = online && d->bms_detail && pack >= 0;
    /* the detail views draw their own levels: the battery stays empty behind them */
    bms_battery_set_soc(c->bat, d->bms_detail ? 0 : soc, charging && !d->bms_detail, online);
    set_color(c->title, online ? UI_COL_TEXT : UI_COL_DIM);

    show(c->main, online && !d->bms_detail);
    show(c->cells, cell_detail);
    show(c->bank, bank_detail);
    for (int i = 0; i < BMS_PACK_COUNT - 1; i++) {
        show(c->div[i], bank_detail);
    }

    if (online && !d->bms_detail) {
        main_update(c, d, pack);
    } else if (cell_detail) {
        cells_update(c, &d->bms.pack[pack]);
    } else if (bank_detail) {
        bank_update(c, d);
    }
    /* the band is only there while there is something to say */
    const int n_warn = d->have_bms && !d->bms_detail ? warn_update(c, d) : 0;
    show(c->warn, n_warn > 0);
}

lv_obj_t *bms_centre_plot(const bms_centre_t *c)
{
    return c->plot;
}

const char *bms_centre_title(const bms_centre_t *c)
{
    return lv_label_get_text(c->title);
}
