/* Dashboard state, layout and input. */
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "bms_link.h"
#include "cooler_link.h"
#include "dash_layout.h"
#include "dash_state.h"
#include "link_json.h"
#include "link_proto.h"

int g_fail, g_checks;

static const char HELLO_L[] = "{\"t\":\"hello\",\"v\":1,\"node\":\"cool\",\"side\":\"L\",\"fw\":\"0.1.0\"}";

static void cool_line(char *buf, size_t cap, cooler_src_t src, cooler_band_t band)
{
    cooler_status_t s;
    memset(&s, 0, sizeof s);
    s.src = src;
    s.band = band;
    s.have_valid = true;
    s.motor_c = 60;
    s.valid_age_ms = 0;
    cooler_link_encode_status(&s, 1, buf, cap);
}

/* Side L reports `ovr` in band `band`; returns after the dash has seen it at `t`. */
static void feed_mode(dash_state_t *d, cooler_src_t src, cooler_band_t band, cooler_ovr_t ovr,
                      uint32_t t)
{
    char line[512];
    cooler_status_t s;
    memset(&s, 0, sizeof s);
    s.src = src;
    s.band = band;
    s.have_valid = true;
    s.motor_c = 60;
    s.pump_ovr = s.fan_ovr = ovr;
    s.pump_on = s.fan_on = ovr != OVR_OFF;
    cooler_link_encode_status(&s, 1, line, sizeof line);
    dash_on_line(d, DASH_LINK_COOL_L, line, t);
    dash_tick(d, t);
}

static void bms_line(char *buf, size_t cap, bool pack2_online)
{
    static system_model_t m;
    static warning_set_t w;
    static const snapshot_meta_t meta = { "3f9a0c27d1e84b56", "1.1.0", 41 };
    bms_model_init(&m);
    for (int i = 0; i < 3; i++) {
        bms_pack_t *p = &m.pack[i];
        p->online = i != 1 || pack2_online;
        if (!p->online) continue;
        p->pack_mv = 52000;
        p->soc_valid = true;
        p->soc_pct_x10 = 800;
    }
    warnings_evaluate(&m, &w);
    bms_link_encode(&m, &w, &meta, 1, buf, cap);
}

static void test_layout_1920x720(void)
{
    dash_layout_t l = dash_layout(1920, 720);
    CHECK(l.left.x == 0 && l.left.y == 0 && l.left.w == 720 && l.left.h == 720);
    CHECK(l.centre.x == 720 && l.centre.y == 0 && l.centre.w == 480 && l.centre.h == 720);
    CHECK(l.right.x == 1200 && l.right.y == 0 && l.right.w == 720 && l.right.h == 720);
}

static void test_layout_1280x480(void)
{
    dash_layout_t l = dash_layout(1280, 480);
    CHECK_EQ(l.centre.w, 320);
    CHECK_EQ(l.left.w, 480);
    CHECK_EQ(l.right.x, 800);
    /* too narrow for the 3/8 rule: the gauges shrink */
    l = dash_layout(1000, 480);
    CHECK_EQ(l.centre.w, 320);
    CHECK_EQ(l.left.w, 340);
    CHECK_EQ(l.right.x + l.right.w, 1000);
}

static void test_cycle_views(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    static const dash_view_t want[] = { DASH_VIEW_PACK1, DASH_VIEW_PACK2, DASH_VIEW_PACK3, DASH_VIEW_BANK };
    for (int i = 0; i < 4; i++) {
        dash_input(&d, DASH_IN_TAP_CENTRE, 100);
        CHECK_EQ(d.view, want[i]);
    }
}

static void test_cycle_with_offline(void)
{
    static char line[LINK_LINE_MAX];
    dash_state_t d;
    dash_init(&d, 0);
    bms_line(line, sizeof line, false);
    dash_on_line(&d, DASH_LINK_BMS, line, 10);
    CHECK(d.have_bms);
    CHECK(!d.bms.pack[1].online);
    dash_input(&d, DASH_IN_TAP_CENTRE, 20);
    dash_input(&d, DASH_IN_TAP_CENTRE, 30);
    CHECK_EQ(d.view, DASH_VIEW_PACK2);
    dash_input(&d, DASH_IN_TAP_CENTRE, 40);
    CHECK_EQ(d.view, DASH_VIEW_PACK3);
}

static void test_long_press_detail(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    dash_input(&d, DASH_IN_LONG_CENTRE, 10);
    CHECK(d.bms_detail);
    dash_input(&d, DASH_IN_TAP_CENTRE, 20);
    CHECK(d.bms_detail);
    CHECK_EQ(d.view, DASH_VIEW_PACK1);
    dash_input(&d, DASH_IN_LONG_CENTRE, 30);
    CHECK(!d.bms_detail);
}

static void test_detail_timeout(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    dash_input(&d, DASH_IN_LONG_CENTRE, 1000);
    dash_input(&d, DASH_IN_TAP_LEFT, 1000);
    CHECK(d.cool[0].detail);
    dash_tick(&d, 1000 + DASH_DETAIL_TIMEOUT_MS - 1);
    CHECK(d.bms_detail && d.cool[0].detail);
    dash_tick(&d, 1000 + DASH_DETAIL_TIMEOUT_MS);
    CHECK(!d.bms_detail && !d.cool[0].detail);
}

static void test_gauge_tap_acks_first(void)
{
    char line[512];
    dash_state_t d;
    dash_init(&d, 0);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 0);
    cool_line(line, sizeof line, SRC_OK, BAND_TOO_HOT);
    dash_on_line(&d, DASH_LINK_COOL_L, line, 100);
    dash_tick(&d, 150);
    CHECK_EQ(alarm_state_kind(&d.cool[0].alarm), ALARM_TOO_HOT);
    CHECK(!alarm_state_acked(&d.cool[0].alarm));
    dash_input(&d, DASH_IN_TAP_LEFT, 200);
    CHECK(alarm_state_acked(&d.cool[0].alarm));
    CHECK(!d.cool[0].detail);
    dash_input(&d, DASH_IN_TAP_LEFT, 300);
    CHECK(d.cool[0].detail);
    /* the right side is in boot grace with no alarm: its tap opens detail */
    CHECK_EQ(alarm_state_kind(&d.cool[1].alarm), ALARM_NONE);
    dash_input(&d, DASH_IN_TAP_RIGHT, 400);
    CHECK(d.cool[1].detail);
}

static void test_cool_link_lost(void)
{
    char line[512];
    dash_state_t d;
    dash_init(&d, 0);
    cool_line(line, sizeof line, SRC_OK, BAND_NORMAL);
    dash_on_line(&d, DASH_LINK_COOL_L, line, 1000);
    dash_tick(&d, 1100);
    CHECK(d.link[DASH_LINK_COOL_L].up);
    CHECK_EQ(dash_cool_status(&d, 0)->src, SRC_OK);
    CHECK_EQ(dash_cool_status(&d, 0)->sample_age_ms, 100);
    CHECK(d.cool[0].outputs_known);
    dash_tick(&d, 1000 + LINK_LOST_MS - 1);
    CHECK(d.link[DASH_LINK_COOL_L].up);
    dash_tick(&d, 1000 + LINK_LOST_MS);
    CHECK(!d.link[DASH_LINK_COOL_L].up);
    CHECK_EQ(dash_cool_status(&d, 0)->src, SRC_STALE);
    CHECK_EQ(alarm_state_kind(&d.cool[0].alarm), ALARM_NO_DATA);
    CHECK(!d.cool[0].outputs_known);
}

static void test_boot_grace(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    dash_tick(&d, 0);
    CHECK_EQ(alarm_state_kind(&d.cool[0].alarm), ALARM_NONE);
    CHECK_EQ(alarm_state_kind(&d.cool[1].alarm), ALARM_NONE);
    dash_tick(&d, 2000);
    CHECK_EQ(alarm_state_kind(&d.cool[0].alarm), ALARM_NONE);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 2500);   /* hello alone does not end it early */
    dash_tick(&d, 2600);
    CHECK_EQ(alarm_state_kind(&d.cool[0].alarm), ALARM_NONE);
    dash_tick(&d, LINK_LOST_MS + 1);
    CHECK_EQ(alarm_state_kind(&d.cool[0].alarm), ALARM_NO_DATA);
    CHECK_EQ(alarm_state_kind(&d.cool[1].alarm), ALARM_NO_DATA);
}

static void test_healthy_link_no_alarm(void)
{
    char line[512];
    dash_state_t d;
    dash_init(&d, 0);
    cool_line(line, sizeof line, SRC_OK, BAND_NORMAL);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 0);
    int bad = 0;
    for (uint32_t t = 0; t <= 10000; t += 250) {
        dash_on_line(&d, DASH_LINK_COOL_L, line, t);
        dash_tick(&d, t);
        if (alarm_state_kind(&d.cool[0].alarm) != ALARM_NONE) bad++;
    }
    CHECK_EQ(bad, 0);
    CHECK(d.link[DASH_LINK_COOL_L].up);
}

static void test_cool_reconnect_cfg(void)
{
    char line[1024];
    cooler_cfg_t c;
    dash_state_t d;
    dash_init(&d, 0);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 0);
    dash_tick(&d, 5000);
    CHECK(!d.link[DASH_LINK_COOL_L].up);
    cooler_cfg_defaults(&c);
    c.gauge_max = 150;
    CHECK(cooler_link_encode_cfg(&c, line, sizeof line) > 0);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 6000);
    dash_on_line(&d, DASH_LINK_COOL_L, line, 6001);
    CHECK(d.link[DASH_LINK_COOL_L].up);
    CHECK(d.cool[0].have_cfg);
    CHECK_EQ(d.cool[0].cfg.gauge_max, 150);
    CHECK_EQ(d.cool[1].cfg.gauge_max == 150, 0);
}

static void test_bad_version(void)
{
    char line[512];
    dash_state_t d;
    dash_init(&d, 0);
    dash_on_line(&d, DASH_LINK_COOL_L,
                 "{\"t\":\"hello\",\"v\":2,\"node\":\"cool\",\"side\":\"L\",\"fw\":\"x\"}", 10);
    CHECK(d.link[DASH_LINK_COOL_L].bad_version);
    cool_line(line, sizeof line, SRC_OK, BAND_NORMAL);
    dash_on_line(&d, DASH_LINK_COOL_L, line, 20);
    CHECK(!d.cool[0].have_st);
    CHECK(d.link[DASH_LINK_COOL_L].up);
}

static void test_wrong_link_and_garbage(void)
{
    static char bms[LINK_LINE_MAX];
    char cool[512];
    dash_state_t d;
    dash_init(&d, 0);
    bms_line(bms, sizeof bms, true);
    cool_line(cool, sizeof cool, SRC_OK, BAND_NORMAL);
    dash_on_line(&d, DASH_LINK_COOL_R, bms, 10);
    dash_on_line(&d, DASH_LINK_BMS, cool, 10);
    CHECK_EQ(d.link[DASH_LINK_COOL_R].dropped, 1);
    CHECK_EQ(d.link[DASH_LINK_BMS].dropped, 1);
    CHECK(!d.have_bms && !d.cool[1].have_st);
    dash_on_line(&d, DASH_LINK_COOL_R, "garbage", 20);
    CHECK_EQ(d.link[DASH_LINK_COOL_R].dropped, 2);
    CHECK(d.link[DASH_LINK_COOL_R].up);
    dash_on_line(&d, DASH_LINK_COOL_R, "{\"t\":\"rep\",\"id\":1,\"rc\":0,\"text\":\"ok\"}", 30);
    CHECK_EQ(d.link[DASH_LINK_COOL_R].dropped, 2);
    CHECK_EQ(d.link[DASH_LINK_COOL_R].lines, 3);
}

static void test_bms_lost(void)
{
    static char bms[LINK_LINE_MAX];
    dash_state_t d;
    dash_init(&d, 0);
    bms_line(bms, sizeof bms, true);
    dash_on_line(&d, DASH_LINK_BMS, bms, 100);
    dash_tick(&d, 200);
    CHECK(d.have_bms);
    /* link stays up on bad bms lines, but the data ages out */
    dash_on_line(&d, DASH_LINK_BMS, "{\"t\":\"bms\",\"seq\":2}", 2000);
    dash_on_line(&d, DASH_LINK_BMS, "{\"t\":\"bms\",\"seq\":3}", 3500);
    dash_tick(&d, 3500);
    CHECK(d.link[DASH_LINK_BMS].up);
    CHECK(!d.have_bms);
    CHECK_EQ(d.link[DASH_LINK_BMS].dropped, 2);
}

static void test_cmd_ids(void)
{
    char a[128], b[128], out[64];
    uint32_t id1 = 0, id2 = 0;
    dash_state_t d;
    dash_init(&d, 0);
    CHECK(dash_cmd_line(&d, "out pump \"on\"", a, sizeof a, &id1) > 0);
    CHECK(dash_cmd_line(&d, "out fan on", b, sizeof b, &id2) > 0);
    CHECK_EQ(id1, 1);
    CHECK_EQ(id2, 2);
    CHECK(lj_get_str(a, "line", out, sizeof out) && strcmp(out, "out pump \"on\"") == 0);
    CHECK(lj_get_str(b, "line", out, sizeof out) && strcmp(out, "out fan on") == 0);
    CHECK(dash_hb_line(&d, a, sizeof a) > 0 && lj_type_is(a, "hb"));
    CHECK_EQ(dash_cmd_line(&d, "x", a, 8, NULL), 0);
}

static void test_rep(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    CHECK_EQ(d.last_rep.seq, 0);
    dash_on_line(&d, DASH_LINK_COOL_L, "{\"t\":\"rep\",\"id\":7,\"rc\":-2,\"text\":\"bad\"}", 10);
    CHECK_EQ(d.last_rep.seq, 1);
    CHECK(d.last_rep.from == DASH_LINK_COOL_L && d.last_rep.id == 7 && d.last_rep.rc == -2);
    CHECK(strcmp(d.last_rep.text, "bad") == 0);
    {   /* too long: truncated with "...", not emptied */
        char line[400];
        char txt[201];
        memset(txt, 'x', 200);
        txt[200] = '\0';
        snprintf(line, sizeof line, "{\"t\":\"rep\",\"id\":9,\"rc\":0,\"text\":\"%s\"}", txt);
        dash_on_line(&d, DASH_LINK_COOL_L, line, 12);
        CHECK_EQ(d.last_rep.seq, 2);
        CHECK_EQ(strlen(d.last_rep.text), sizeof d.last_rep.text - 1);
        CHECK(strcmp(d.last_rep.text + sizeof d.last_rep.text - 4, "...") == 0);
        CHECK(d.last_rep.text[0] == 'x');
        d.last_rep.seq = 1;
    }
    dash_on_line(&d, DASH_LINK_COOL_R, "{\"t\":\"rep\",\"id\":8}", 20);   /* no rc: ignored */
    CHECK_EQ(d.last_rep.seq, 1);
    dash_on_line(&d, DASH_LINK_BMS, "{\"t\":\"rep\",\"id\":1,\"rc\":0}", 30);
    CHECK_EQ(d.last_rep.seq, 2);
    CHECK(d.last_rep.from == DASH_LINK_BMS && d.last_rep.text[0] == '\0');
}

/* Long press on a gauge: AUTO -> ON -> OFF -> AUTO, one command per press. */
static void test_long_press_cycles_mode(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 0);
    CHECK(dash_take_cmd(&d, 0) == NULL);

    feed_mode(&d, SRC_OK, BAND_NORMAL, OVR_AUTO, 100);
    dash_input(&d, DASH_IN_LONG_LEFT, 100);
    const char *c = dash_take_cmd(&d, 0);
    CHECK(c != NULL && strcmp(c, "out on") == 0);
    CHECK(dash_take_cmd(&d, 0) == NULL);              /* taken once */
    CHECK(dash_take_cmd(&d, 1) == NULL);              /* the other side is untouched */
    CHECK(!d.cool[0].detail);                         /* a long press does not open the page */

    feed_mode(&d, SRC_OK, BAND_NORMAL, OVR_ON, 200);
    dash_input(&d, DASH_IN_LONG_LEFT, 200);
    c = dash_take_cmd(&d, 0);
    CHECK(c != NULL && strcmp(c, "out off") == 0);

    feed_mode(&d, SRC_OK, BAND_NORMAL, OVR_OFF, 300);
    dash_input(&d, DASH_IN_LONG_LEFT, 300);
    c = dash_take_cmd(&d, 0);
    CHECK(c != NULL && strcmp(c, "out auto") == 0);

    /* TOO HOT: manual OFF is not allowed, so ON goes back to AUTO */
    feed_mode(&d, SRC_OK, BAND_TOO_HOT, OVR_ON, 400);
    dash_input(&d, DASH_IN_LONG_LEFT, 400);
    c = dash_take_cmd(&d, 0);
    CHECK(c != NULL && strcmp(c, "out auto") == 0);

    /* the right gauge goes to its own side */
    dash_input(&d, DASH_IN_LONG_RIGHT, 500);
    CHECK(dash_take_cmd(&d, 1) == NULL);              /* R has never reported: no signal */
}

/* No signal: the node keeps both outputs ON in AUTO; a long press sends nothing. */
static void test_long_press_without_signal(void)
{
    dash_state_t d;
    dash_init(&d, 0);
    dash_on_line(&d, DASH_LINK_COOL_L, HELLO_L, 0);
    const cooler_src_t bad[] = { SRC_STALE, SRC_FAULT, SRC_BUS_OFF, SRC_CFG_INVALID, SRC_WAITING };
    uint32_t t = 100;
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++, t += 100) {
        feed_mode(&d, bad[i], BAND_NORMAL, OVR_AUTO, t);
        dash_input(&d, DASH_IN_LONG_LEFT, t);
        CHECK(dash_take_cmd(&d, 0) == NULL);
    }
    /* link lost: the last status said OK, but it is too old */
    feed_mode(&d, SRC_OK, BAND_NORMAL, OVR_AUTO, 1000);
    dash_tick(&d, 1000 + LINK_LOST_MS);
    dash_input(&d, DASH_IN_LONG_LEFT, 1000 + LINK_LOST_MS);
    CHECK(dash_take_cmd(&d, 0) == NULL);
}

int main(void)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "rep",                test_rep },
        { "layout 1920x720",    test_layout_1920x720 },
        { "layout 1280x480",    test_layout_1280x480 },
        { "cycle views",        test_cycle_views },
        { "cycle with offline", test_cycle_with_offline },
        { "long press detail",  test_long_press_detail },
        { "detail timeout",     test_detail_timeout },
        { "gauge tap acks",     test_gauge_tap_acks_first },
        { "cool link lost",     test_cool_link_lost },
        { "boot grace",         test_boot_grace },
        { "healthy no alarm",   test_healthy_link_no_alarm },
        { "cool reconnect cfg", test_cool_reconnect_cfg },
        { "bad version",        test_bad_version },
        { "wrong link, garbage", test_wrong_link_and_garbage },
        { "bms lost",           test_bms_lost },
        { "cmd ids",            test_cmd_ids },
        { "long press cycles",  test_long_press_cycles_mode },
        { "long press no signal", test_long_press_without_signal },
    };
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        const int before = g_fail;
        tests[i].fn();
        printf("%-24s %s\n", tests[i].name, g_fail == before ? "ok" : "FAILED");
    }
    printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
