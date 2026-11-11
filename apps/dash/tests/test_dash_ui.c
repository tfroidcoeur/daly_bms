/*
 * The dashboard screen on a 1920 x 720 dummy display (buffers, no output): the
 * centre title follows the view, the zones turn touches into dash inputs, and
 * the battery's fill tracks the state of charge.
 */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "bms_battery.h"
#include "dash_layout.h"
#include "dash_ui.h"
#include "lvgl_private.h"   /* lv_indev_t.long_press_time: LVGL has no getter */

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
    CHECK_EQ(g_n_in, 4);
    CHECK_EQ(g_in[0], DASH_IN_TAP_CENTRE);
    CHECK_EQ(g_in[1], DASH_IN_LONG_CENTRE);
    CHECK_EQ(g_in[2], DASH_IN_TAP_LEFT);
    CHECK_EQ(g_in[3], DASH_IN_TAP_RIGHT);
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
    test_centre_offline_and_lost();
    test_battery_fill_tracks_soc();
    test_battery_offline_empty();
    printf("dash_ui: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
