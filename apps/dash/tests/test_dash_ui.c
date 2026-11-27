/*
 * The dashboard screen on a 1920 x 720 dummy display (buffers, no output): the
 * centre title follows the view, the zones turn touches into dash inputs, the
 * battery's fill tracks the state of charge, nothing stale shows offline, the
 * warnings band puts the worst first, and an unchanged update redraws nothing.
 */
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "cooler_link.h"
#include "link_proto.h"
#include "bms_battery.h"
#include "bms_centre.h"
#include "dash_layout.h"
#include "dash_ui.h"
#include "ui_theme.h"
#include "warnings.h"
#include "lvgl_private.h"   /* lv_indev_t.long_press_time, lv_display_t.inv_p: no getters */

int g_fail, g_checks;

#define DISP_W 1920
#define DISP_H 720
#define BUF_ROWS 40

static uint8_t g_buf[DISP_W * BUF_ROWS * 2];
static dash_state_t g_d;            /* not copyable after dash_init */

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    (void)area;
    (void)px;
    lv_display_flush_ready(disp);
}

static lv_obj_t *new_screen(void)
{
    static lv_display_t *disp;
    if (disp == NULL) {
        disp = lv_display_create(DISP_W, DISP_H);
        lv_display_set_flush_cb(disp, flush_cb);
        lv_display_set_buffers(disp, g_buf, NULL, sizeof g_buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    }
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_screen_load(scr);
    return scr;
}

/* Shown: neither the object nor any ancestor is hidden. */
static bool shown(lv_obj_t *o)
{
    for (; o != NULL; o = lv_obj_get_parent(o)) {
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    }
    return true;
}

/* A shown label under `root` whose text is `txt`. */
static bool shows_text(lv_obj_t *root, const char *txt)
{
    const uint32_t n = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(root, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class) && shown(c) &&
            strcmp(lv_label_get_text(c), txt) == 0) {
            return true;
        }
        if (shows_text(c, txt)) return true;
    }
    return false;
}

static void pack_online(bms_pack_t *p, uint16_t soc_x10)
{
    p->online = true;
    p->soc_valid = true;
    p->soc_pct_x10 = soc_x10;
    p->pack_mv = 80000;
    p->pack_ma = -42000;
    p->charge_state = 2;
    p->cell_count = 24;
    p->cell_min_mv = 3320;
    p->cell_max_mv = 3340;
}

static lv_indev_t *g_indev;

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->state = LV_INDEV_STATE_RELEASED;
}

static dash_input_t g_in[8];
static int g_n_in;
static void *g_ctx_seen;

static void on_input(dash_input_t in, void *ctx)
{
    if (g_n_in < 8) g_in[g_n_in++] = in;
    g_ctx_seen = ctx;
}

static void test_centre_title_follows_view(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);
    dash_ui_update(&g_d, 0);
    CHECK(strcmp(dash_ui_centre_title(), "BANK") == 0);

    dash_input(&g_d, DASH_IN_TAP_CENTRE, 10);
    dash_ui_update(&g_d, 10);
    CHECK(strcmp(dash_ui_centre_title(), "PACK 1") == 0);

    dash_input(&g_d, DASH_IN_TAP_CENTRE, 20);
    dash_input(&g_d, DASH_IN_TAP_CENTRE, 30);
    dash_input(&g_d, DASH_IN_TAP_CENTRE, 40);
    dash_ui_update(&g_d, 40);
    CHECK(strcmp(dash_ui_centre_title(), "BANK") == 0);
    lv_refr_now(NULL);
}

static void test_zone_events(void)
{
    lv_obj_t *scr = new_screen();
    int ctx_token = 0;
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, &ctx_token);
    dash_ui_update(&g_d, 0);
    lv_obj_update_layout(scr);

    /* the zones are full height and follow dash_layout */
    const dash_layout_t l = dash_layout(DISP_W, DISP_H);
    const dash_rect_t r[DASH_ZONE_COUNT] = { l.left, l.centre, l.right };
    for (int z = 0; z < DASH_ZONE_COUNT; z++) {
        lv_area_t a;
        lv_obj_get_coords(dash_ui_zone((dash_zone_t)z), &a);
        CHECK_EQ(a.x1, r[z].x);
        CHECK_EQ(lv_area_get_width(&a), r[z].w);
        CHECK_EQ(a.y1, 0);
        CHECK_EQ(lv_area_get_height(&a), DISP_H);
    }

    g_n_in = 0;
    lv_obj_send_event(dash_ui_zone(DASH_ZONE_CENTRE), LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_send_event(dash_ui_zone(DASH_ZONE_CENTRE), LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(dash_ui_zone(DASH_ZONE_LEFT), LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_send_event(dash_ui_zone(DASH_ZONE_RIGHT), LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_send_event(dash_ui_zone(DASH_ZONE_LEFT), LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(dash_ui_zone(DASH_ZONE_RIGHT), LV_EVENT_LONG_PRESSED, NULL);
    CHECK_EQ(g_n_in, 6);
    CHECK_EQ(g_in[0], DASH_IN_TAP_CENTRE);
    CHECK_EQ(g_in[1], DASH_IN_LONG_CENTRE);
    CHECK_EQ(g_in[2], DASH_IN_TAP_LEFT);
    CHECK_EQ(g_in[3], DASH_IN_TAP_RIGHT);
    CHECK_EQ(g_in[4], DASH_IN_LONG_LEFT);
    CHECK_EQ(g_in[5], DASH_IN_LONG_RIGHT);
    CHECK(g_ctx_seen == &ctx_token);

    /* a touch on a child (the battery, the gauge's detail page) reaches the zone */
    g_n_in = 0;
    lv_obj_send_event(lv_obj_get_child(dash_ui_zone(DASH_ZONE_CENTRE), 0), LV_EVENT_SHORT_CLICKED,
                      NULL);
    lv_obj_send_event(lv_obj_get_child(dash_ui_zone(DASH_ZONE_RIGHT), -1), LV_EVENT_SHORT_CLICKED,
                      NULL);
    CHECK_EQ(g_n_in, 2);
    CHECK_EQ(g_in[0], DASH_IN_TAP_CENTRE);
    CHECK_EQ(g_in[1], DASH_IN_TAP_RIGHT);

    /* the pointer uses the dashboard's long-press time */
    CHECK_EQ(g_indev->long_press_time, DASH_LONG_PRESS_MS);
}

static void test_side_detail_and_link_version(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);
    dash_ui_update(&g_d, 0);
    CHECK(shows_text(dash_ui_zone(DASH_ZONE_LEFT), "LINK L"));
    CHECK(shows_text(dash_ui_zone(DASH_ZONE_RIGHT), "LINK R"));

    g_d.link[DASH_LINK_COOL_R].bad_version = true;
    dash_ui_update(&g_d, 10);
    CHECK(shows_text(dash_ui_zone(DASH_ZONE_RIGHT), "LINK VERSION"));
    CHECK(shows_text(dash_ui_zone(DASH_ZONE_LEFT), "LINK L"));
    lv_refr_now(NULL);
}

static void test_no_data_overlay_hides_outputs(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);

    cooler_status_t s;
    memset(&s, 0, sizeof s);
    s.src = SRC_OK;
    s.band = BAND_NORMAL;
    s.have_valid = true;
    s.motor_c = 60;
    s.pump_on = true;
    char line[512];
    cooler_link_encode_status(&s, 1, line, sizeof line);
    dash_on_line(&g_d, DASH_LINK_COOL_L, line, 1000);
    dash_tick(&g_d, 1100);
    dash_ui_update(&g_d, 1100);
    CHECK(!shows_text(scr, "PUMP ? - FAN ?"));

    dash_tick(&g_d, 1000 + LINK_LOST_MS);       /* link lost */
    CHECK_EQ(alarm_state_kind(&g_d.cool[0].alarm), ALARM_NO_DATA);
    dash_ui_update(&g_d, 1000 + LINK_LOST_MS);
    CHECK(shows_text(scr, "PUMP ? - FAN ?"));
    CHECK(!shows_text(scr, "PUMP ON - FAN OFF"));
    lv_refr_now(NULL);
}

static void test_bms_link_version(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);
    g_d.link[DASH_LINK_BMS].bad_version = true;
    dash_ui_update(&g_d, 0);
    CHECK(shows_text(dash_ui_zone(DASH_ZONE_CENTRE), "LINK VERSION"));
    CHECK(!shows_text(dash_ui_zone(DASH_ZONE_CENTRE), "NO BMS DATA"));
    lv_refr_now(NULL);
}

static void test_centre_offline_and_lost(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);
    lv_obj_t *centre = dash_ui_zone(DASH_ZONE_CENTRE);

    /* no BMS data yet */
    dash_ui_update(&g_d, 0);
    CHECK(shows_text(centre, "NO BMS DATA"));

    /* data: packs 1 and 3 online, pack 2 offline */
    pack_online(&g_d.bms.pack[0], 820);
    pack_online(&g_d.bms.pack[2], 780);
    g_d.have_bms = true;
    dash_ui_update(&g_d, 10);
    CHECK(!shows_text(centre, "NO BMS DATA"));
    CHECK(!shows_text(centre, "OFFLINE"));
    CHECK(shows_text(centre, "80"));            /* mean of 82.0 and 78.0 */

    dash_input(&g_d, DASH_IN_TAP_CENTRE, 20);
    dash_input(&g_d, DASH_IN_TAP_CENTRE, 20);   /* PACK 2 */
    dash_ui_update(&g_d, 20);
    CHECK(strcmp(dash_ui_centre_title(), "PACK 2") == 0);
    CHECK(shows_text(centre, "OFFLINE"));
    CHECK(!shows_text(centre, "80"));
    lv_refr_now(NULL);

    /* the link is lost: no stale numbers */
    dash_input(&g_d, DASH_IN_TAP_CENTRE, 30);   /* PACK 3 */
    dash_ui_update(&g_d, 30);
    CHECK(shows_text(centre, "78"));
    g_d.have_bms = false;
    dash_ui_update(&g_d, 40);
    CHECK(shows_text(centre, "NO BMS DATA"));
    CHECK(!shows_text(centre, "78"));
    lv_refr_now(NULL);
}

static lv_obj_t *battery_parent(void)
{
    lv_obj_t *scr = new_screen();
    lv_obj_t *p = lv_obj_create(scr);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, 480, 720);
    return p;
}

static void test_battery_fill_tracks_soc(void)
{
    bms_battery_t *b = bms_battery_create(battery_parent());
    CHECK(b != NULL);
    lv_obj_update_layout(bms_battery_body(b));
    const int32_t h = lv_obj_get_content_height(bms_battery_body(b));
    CHECK(h > 400);

    bms_battery_set_soc(b, 500, false, true);
    CHECK(LV_ABS(bms_battery_fill_px(b) - h / 2) <= 1);
    bms_battery_set_soc(b, 0, false, true);
    CHECK_EQ(bms_battery_fill_px(b), 0);
    bms_battery_set_soc(b, 1000, true, true);
    CHECK_EQ(bms_battery_fill_px(b), h);
    bms_battery_set_soc(b, 1200, false, true);  /* clamped */
    CHECK_EQ(bms_battery_fill_px(b), h);
    CHECK(!shows_text(bms_battery_body(b), "OFFLINE"));
    lv_refr_now(NULL);
}

static void test_battery_offline_empty(void)
{
    bms_battery_t *b = bms_battery_create(battery_parent());
    bms_battery_set_soc(b, 500, true, false);
    CHECK_EQ(bms_battery_fill_px(b), 0);
    CHECK(shows_text(bms_battery_body(b), "OFFLINE"));
    lv_refr_now(NULL);

    bms_battery_set_message(b, "NO BMS DATA");
    CHECK(shows_text(bms_battery_body(b), "NO BMS DATA"));
    bms_battery_set_soc(b, 500, false, true);
    CHECK(!shows_text(bms_battery_body(b), "NO BMS DATA"));
    CHECK(bms_battery_fill_px(b) > 0);
}

/* ------------------------------------------------------------------ helpers for the views */

static void pack_cells(bms_pack_t *p, uint8_t n)
{
    p->cells_valid = true;
    p->cell_count = n;
    for (int i = 0; i < n; i++) {
        p->cell_mv[i] = (uint16_t)(3300 + i % 7);
    }
    p->balance_bits = n > 0 ? ~0ull >> (64 - n) : 0;
    p->temps_valid = true;
    p->temp_count = 2;
    p->temp_c[0] = 21;
    p->temp_c[1] = 23;
    p->temp_minmax_valid = true;
    p->temp_min_c = 21;
    p->temp_max_c = 23;
}

static void all_packs_online(void)
{
    for (int i = 0; i < BMS_PACK_COUNT; i++) {
        pack_online(&g_d.bms.pack[i], (uint16_t)(700 + 50 * i));
        pack_cells(&g_d.bms.pack[i], 24);
    }
    g_d.have_bms = true;
}

static bool has_digit(const char *s)
{
    for (; *s; s++) {
        if (*s >= '0' && *s <= '9') return true;
    }
    return false;
}

/* A line of the warnings band: starts with one of the current warnings. */
static bool is_warning_line(const char *txt)
{
    warning_set_t ws;
    warnings_evaluate(&g_d.bms, &ws);
    char buf[64];
    for (int i = 0; i < ws.count; i++) {
        warnings_format(&ws.item[i], buf, sizeof buf);
        if (strncmp(txt, buf, strlen(buf)) == 0) return true;
    }
    return false;
}

/* Shown labels under `root` holding a number, bar the title and the warning lines
 * (both name packs by number); shown arcs count too. */
static int shown_numbers(lv_obj_t *root, bool report)
{
    int n = 0;
    const uint32_t cnt = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *c = lv_obj_get_child(root, (int32_t)i);
        if (!shown(c)) continue;
        if (lv_obj_check_type(c, &lv_arc_class)) {
            n++;
        } else if (lv_obj_check_type(c, &lv_label_class)) {
            const char *t = lv_label_get_text(c);
            if (has_digit(t) && strcmp(t, dash_ui_centre_title()) != 0 && !is_warning_line(t)) {
                if (report) printf("  stale: \"%s\"\n", t);
                n++;
            }
        }
        n += shown_numbers(c, report);
    }
    return n;
}

static lv_obj_t *label_with_text(lv_obj_t *root, const char *txt)
{
    const uint32_t cnt = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *c = lv_obj_get_child(root, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class) && shown(c) &&
            strcmp(lv_label_get_text(c), txt) == 0) {
            return c;
        }
        lv_obj_t *r = label_with_text(c, txt);
        if (r != NULL) return r;
    }
    return NULL;
}

/* ------------------------------------------------------------------ more tests */

/* Each view goes from live numbers to offline, then to no BMS data: no number survives. */
static void test_offline_hides_every_number(void)
{
    static const struct { dash_view_t view; bool detail; } k_case[] = {
        { DASH_VIEW_PACK2, false },     /* main view */
        { DASH_VIEW_PACK2, true },      /* pack detail */
        { DASH_VIEW_BANK, false },      /* bank */
        { DASH_VIEW_BANK, true },       /* bank detail */
    };
    for (size_t k = 0; k < sizeof k_case / sizeof k_case[0]; k++) {
        lv_obj_t *scr = new_screen();
        dash_init(&g_d, 0);
        dash_ui_create(scr, &g_d, on_input, NULL);
        lv_obj_t *centre = dash_ui_zone(DASH_ZONE_CENTRE);
        all_packs_online();
        g_d.view = k_case[k].view;
        g_d.bms_detail = k_case[k].detail;
        dash_ui_update(&g_d, 10);
        CHECK(shown_numbers(centre, false) > 0);
        lv_refr_now(NULL);

        /* offline: the pack shown, or (bank) every pack */
        for (int i = 0; i < BMS_PACK_COUNT; i++) {
            if (k_case[k].view == DASH_VIEW_BANK || i == 1) g_d.bms.pack[i].online = false;
        }
        dash_ui_update(&g_d, 20);
        CHECK(shows_text(centre, "OFFLINE"));
        CHECK_EQ(shown_numbers(centre, true), 0);
        lv_refr_now(NULL);

        g_d.have_bms = false;
        dash_ui_update(&g_d, 30);
        CHECK(shows_text(centre, "NO BMS DATA"));
        CHECK_EQ(shown_numbers(centre, true), 0);
        lv_refr_now(NULL);
    }
}

static void test_warnings_worst_first(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);
    lv_obj_t *centre = dash_ui_zone(DASH_ZONE_CENTRE);

    /* none: no band at all, and no placeholder text */
    all_packs_online();
    dash_ui_update(&g_d, 10);
    CHECK(!shows_text(centre, "NO WARNINGS"));

    /* a warning only: the band appears, but it is not red */
    g_d.bms.pack[0].soc_pct_x10 = 150;      /* low SoC: a warning */
    dash_ui_update(&g_d, 20);
    warning_set_t ws;
    warnings_evaluate(&g_d.bms, &ws);
    CHECK_EQ(ws.count, 1);
    char warn[64], alarm[64];
    warnings_format(&ws.item[0], warn, sizeof warn);
    lv_obj_t *lw0 = label_with_text(centre, warn);
    CHECK(lw0 != NULL);
    lv_obj_t *band = lw0 != NULL ? lv_obj_get_parent(lw0) : centre;
    CHECK(shown(band));
    CHECK(!lv_color_eq(lv_obj_get_style_bg_color(band, 0), UI_COL_TOO_HOT));

    /* cleared again: the band goes away */
    g_d.bms.pack[0].soc_pct_x10 = 800;
    dash_ui_update(&g_d, 25);
    CHECK(!shown(band));
    g_d.bms.pack[0].soc_pct_x10 = 150;
    dash_ui_update(&g_d, 27);
    CHECK(shown(band));

    /* then an alarm on a later pack: it goes first and the band turns red */
    g_d.bms.pack[2].online = false;
    dash_ui_update(&g_d, 30);
    warnings_evaluate(&g_d.bms, &ws);
    CHECK_EQ(ws.count, 2);
    for (int i = 0; i < ws.count; i++) {
        if (ws.item[i].level == WARN_LEVEL_ALARM) warnings_format(&ws.item[i], alarm, sizeof alarm);
    }
    lv_obj_update_layout(scr);
    lv_obj_t *la = label_with_text(centre, alarm), *lw = label_with_text(centre, warn);
    CHECK(la != NULL && lw != NULL);
    if (la != NULL && lw != NULL) {
        CHECK(lv_obj_get_y(la) < lv_obj_get_y(lw));
        CHECK(lv_obj_get_parent(la) == band);
    }
    CHECK(lv_color_eq(lv_obj_get_style_bg_color(band, 0), UI_COL_TOO_HOT));
    lv_refr_now(NULL);
}

/* The pack detail at no cells and at the most cells: draws, and every bar is in the body. */
static void test_cell_plot_extremes(void)
{
    const dash_layout_t l = dash_layout(DISP_W, DISP_H);
    static const uint8_t k_n[] = { 0, 1, 24, BMS_MAX_CELLS };
    for (size_t k = 0; k < sizeof k_n / sizeof k_n[0]; k++) {
        const int n = k_n[k];
        lv_obj_t *p = lv_obj_create(new_screen());
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, l.centre.w, DISP_H);
        bms_centre_t *c = bms_centre_create(p);
        CHECK(c != NULL);
        if (c == NULL) return;

        dash_init(&g_d, 0);
        all_packs_online();
        pack_cells(&g_d.bms.pack[0], (uint8_t)n);
        g_d.view = DASH_VIEW_PACK1;
        g_d.bms_detail = true;
        bms_centre_update(c, &g_d, 10);
        lv_refr_now(NULL);                  /* draws the plot */
        CHECK(shows_text(p, n == 0 ? "--" : "SPREAD"));
        if (n == 0) continue;

        lv_obj_t *plot = bms_centre_plot(c);
        lv_area_t body, pa, bar, prev = { 0 };
        lv_obj_get_content_coords(lv_obj_get_parent(lv_obj_get_parent(plot)), &body);
        lv_obj_get_coords(plot, &pa);
        CHECK(lv_area_is_in(&pa, &body, 0));
        int outside = 0, overlap = 0;
        for (int i = 0; i < n; i++) {
            bms_centre_cell_bar(&pa, n, i, &bar);
            if (!lv_area_is_in(&bar, &pa, 0) || lv_area_get_width(&bar) < 2 ||
                lv_area_get_height(&bar) < 100) {
                outside++;
            }
            if (i > 0 && bar.x1 <= prev.x2) overlap++;
            prev = bar;
        }
        CHECK_EQ(outside, 0);
        CHECK_EQ(overlap, 0);
    }
}

/* A second update with the same state invalidates nothing, in every view. */
static void test_unchanged_update_is_quiet(void)
{
    lv_obj_t *scr = new_screen();
    dash_init(&g_d, 0);
    dash_ui_create(scr, &g_d, on_input, NULL);
    lv_display_t *disp = lv_display_get_default();
    all_packs_online();
    g_d.bms.pack[0].soc_pct_x10 = 150;      /* a warning in the band */
    for (int v = 0; v < DASH_VIEW_COUNT * 2; v++) {
        g_d.view = (dash_view_t)(v % DASH_VIEW_COUNT);
        g_d.bms_detail = v >= DASH_VIEW_COUNT;
        dash_ui_update(&g_d, 100);
        lv_refr_now(NULL);
        dash_ui_update(&g_d, 100);
        lv_obj_update_layout(scr);
        if (disp->inv_p != 0) printf("  view %d detail %d: %u areas\n", v % DASH_VIEW_COUNT,
                                     g_d.bms_detail, (unsigned)disp->inv_p);
        CHECK_EQ(disp->inv_p, 0);
        lv_refr_now(NULL);
    }
}

int main(void)
{
    lv_init();
    new_screen();                   /* the display, before the pointer */
    g_indev = lv_indev_create();
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_indev, read_cb);
    test_centre_title_follows_view();
    test_zone_events();
    test_side_detail_and_link_version();
    test_no_data_overlay_hides_outputs();
    test_bms_link_version();
    test_centre_offline_and_lost();
    test_battery_fill_tracks_soc();
    test_battery_offline_empty();
    test_offline_hides_every_number();
    test_warnings_worst_first();
    test_cell_plot_extremes();
    test_unchanged_update_is_quiet();
    printf("dash_ui: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
