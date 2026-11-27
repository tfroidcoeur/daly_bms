#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "cooler_cmd.h"
#include "cooler_link.h"
#include "link_json.h"
#include "link_node.h"
#include "link_proto.h"
#include "tests.h"

static cooler_status_t sample_status(void)
{
    cooler_status_t s;
    memset(&s, 0, sizeof s);
    s.src = SRC_OK;
    s.band = BAND_NORMAL;
    s.have_valid = true;
    s.motor_c = 63;
    s.has_heatsink = true;
    s.heatsink_c = 45;
    s.pump_on = true;
    s.pump_ovr = OVR_AUTO;
    s.fan_ovr = OVR_ON;
    s.sample_age_ms = 120;
    s.valid_age_ms = UINT32_MAX;
    s.min_c = 20;
    s.max_c = 63;
    s.sample_count = 812;
    return s;
}

static void test_status_roundtrip(void)
{
    cooler_status_t a = sample_status(), b;
    char buf[512];
    uint32_t seq = 0;
    size_t n = cooler_link_encode_status(&a, 42, buf, sizeof buf);
    CHECK(n > 0 && buf[n - 1] == '\n');
    CHECK(strstr(buf, "\"vage\":-1") != NULL);
    memset(&b, 0xAA, sizeof b);
    CHECK(cooler_link_decode_status(buf, &b, &seq));
    CHECK_EQ(seq, 42);
    CHECK_EQ(b.src, a.src);
    CHECK_EQ(b.band, a.band);
    CHECK_EQ(b.in_grace, a.in_grace);
    CHECK_EQ(b.have_valid, 1);
    CHECK_EQ(b.motor_c, 63);
    CHECK_EQ(b.has_heatsink, 1);
    CHECK_EQ(b.heatsink_c, 45);
    CHECK_EQ(b.pump_on, 1);
    CHECK_EQ(b.fan_on, 0);
    CHECK_EQ(b.pump_ovr, OVR_AUTO);
    CHECK_EQ(b.fan_ovr, OVR_ON);
    CHECK_EQ(b.sample_age_ms, 120);
    CHECK(b.valid_age_ms == UINT32_MAX);
    CHECK_EQ(b.min_c, 20);
    CHECK_EQ(b.max_c, 63);
    CHECK_EQ(b.sample_count, 812);
    CHECK_EQ(b.pump_changed_ms, 0);
    CHECK_EQ(b.fan_changed_ms, 0);
}

static void test_status_golden(void)
{
    cooler_status_t a = sample_status();
    char buf[512];
    cooler_link_encode_status(&a, 42, buf, sizeof buf);
    CHECK(strcmp(buf,
        "{\"t\":\"cool\",\"seq\":42,\"src\":\"ok\",\"band\":\"normal\",\"grace\":0,"
        "\"valid\":1,\"motor\":63,\"hs_ok\":1,\"hs\":45,\"pump\":1,\"fan\":0,"
        "\"pump_ovr\":\"auto\",\"fan_ovr\":\"on\",\"age\":120,\"vage\":-1,"
        "\"min\":20,\"max\":63,\"n\":812}\n") == 0);
}

static void test_status_bad(void)
{
    cooler_status_t a = sample_status(), b = a;
    char buf[512];
    uint32_t seq = 7;
    cooler_link_encode_status(&a, 1, buf, sizeof buf);
    char tiny[16];
    CHECK_EQ(cooler_link_encode_status(&a, 1, tiny, sizeof tiny), 0);
    CHECK(!cooler_link_decode_status("{\"t\":\"cool\"}", &b, &seq));
    CHECK(!cooler_link_decode_status("garbage", &b, &seq));
    CHECK_EQ(seq, 7);
    /* only -1 means "none"; other negative ages are rejected */
    cooler_link_encode_status(&a, 1, buf, sizeof buf);
    char *p = strstr(buf, "\"vage\":-1");
    CHECK(p != NULL);
    if (p) {
        p[8] = '2';
        CHECK(!cooler_link_decode_status(buf, &b, &seq));
    }
}

static void test_status_encode_bad_enum(void)
{
    cooler_status_t a = sample_status();
    char buf[512];
    a.band = (cooler_band_t)9;
    CHECK_EQ(cooler_link_encode_status(&a, 1, buf, sizeof buf), 0);
    a = sample_status();
    a.fan_ovr = (cooler_ovr_t)-1;
    CHECK_EQ(cooler_link_encode_status(&a, 1, buf, sizeof buf), 0);
}

static void test_cfg_roundtrip(void)
{
    cooler_cfg_t a, b;
    char buf[1024];
    cooler_cfg_defaults(&a);
    a.pump_on = 70;
    a.cob_id = 0x282;
    size_t n = cooler_link_encode_cfg(&a, buf, sizeof buf);
    CHECK(n > 0 && strncmp(buf, "{\"t\":\"cfg\"", 10) == 0);
    memset(&b, 0, sizeof b);
    CHECK(cooler_link_decode_cfg(buf, &b));
    CHECK_EQ(b.pump_on, 70);
    CHECK_EQ(b.cob_id, 0x282);
    CHECK_EQ(b.pump_off, a.pump_off);
    CHECK_EQ(b.cool_max, a.cool_max);
    CHECK_EQ(b.override_ms, a.override_ms);
    CHECK_EQ(b.can_bitrate, a.can_bitrate);
    CHECK_EQ(b.heatsink_offset, a.heatsink_offset);
}

static void test_cfg_invalid_rejected(void)
{
    cooler_cfg_t c;
    cooler_cfg_defaults(&c);
    c.pump_on = 71;
    cooler_cfg_t before = c;
    CHECK(!cooler_link_decode_cfg("{\"t\":\"cfg\",\"pump_on\":\"30\",\"pump_off\":\"40\"}", &c));
    CHECK(memcmp(&c, &before, sizeof c) == 0);
}

/* ---- node ---- */
typedef struct {
    cooler_cfg_t     cfg;
    cooler_t         cooler;
    cooler_cmd_ctx_t ctx;
    link_node_t      node;
    char             out[4096];
    int              writes;
} nx_t;

static void wr(void *user, const char *buf, size_t n)
{
    nx_t *x = user;
    x->writes++;
    snprintf(x->out, sizeof x->out, "%.*s", (int)n, buf);
}

static uint32_t now0(void *u) { (void)u; return 1000; }

static void nx_init(nx_t *x)
{
    memset(x, 0, sizeof *x);
    cooler_cfg_defaults(&x->cfg);
    x->cfg.boot_grace_ms = 0;
    cooler_init(&x->cooler, &x->cfg, 1000);
    x->ctx.cfg = &x->cfg;
    x->ctx.cooler = &x->cooler;
    x->ctx.print = link_node_print;
    x->ctx.user = &x->node;
    x->ctx.now_ms = now0;
    size_t n;
    x->node.cmds = cooler_cmd_bind(&x->ctx, &n);
    x->node.ncmds = n;
    x->node.node = "cool";
    x->node.side = "L";
    x->node.fw = "0.1.0";
    x->node.write = wr;
    x->node.user = x;
    link_node_init(&x->node, 0);
}

static void test_node_cmd_reply(void)
{
    nx_t x;
    nx_init(&x);
    sevcon_sample_t smp = { 30, true, 30 };         /* a signal: manual control is allowed */
    cooler_on_sample(&x.cooler, &smp, 1000);
    link_node_on_line(&x.node, "{\"t\":\"cmd\",\"id\":4,\"line\":\"out on\"}", 1000);
    CHECK_EQ(x.writes, 1);
    CHECK(lj_type_is(x.out, "rep"));
    long long v = -1;
    CHECK(lj_get_int(x.out, "id", &v) && v == 4);
    CHECK(lj_get_int(x.out, "rc", &v) && v == 0);
    CHECK_EQ(x.cooler.ovr, OVR_ON);
    CHECK(strlen(x.out) < LINK_LINE_MAX);

    /* multi-line output is joined with \n */
    link_node_on_line(&x.node, "{\"t\":\"cmd\",\"id\":5,\"line\":\"cfg show\"}", 1000);
    CHECK_EQ(x.writes, 2);
    CHECK(strstr(x.out, "\\n") != NULL);
    CHECK(strstr(x.out, "pump_on") != NULL);
}

static void test_node_unknown_cmd(void)
{
    nx_t x;
    nx_init(&x);
    link_node_on_line(&x.node, "{\"t\":\"cmd\",\"id\":9,\"line\":\"nonsense\"}", 1000);
    long long v = 0;
    CHECK_EQ(x.writes, 1);
    CHECK(lj_get_int(x.out, "rc", &v) && v == CMD_UNKNOWN);
}

static nx_t *g_nx;

static int cmd_flood(int argc, char **argv)
{
    (void)argc; (void)argv;
    for (int i = 0; i < 400; i++) {
        link_node_print(&g_nx->node, "0123456789 flood line of output");
    }
    return 7;
}

static void test_node_capture_truncation(void)
{
    static const cmd_t tbl[] = { { "flood", "prints a lot", cmd_flood } };
    nx_t x;
    nx_init(&x);
    g_nx = &x;
    x.node.cmds = tbl;
    x.node.ncmds = 1;
    link_node_on_line(&x.node, "{\"t\":\"cmd\",\"id\":11,\"line\":\"flood\"}", 1000);
    CHECK_EQ(x.writes, 1);
    CHECK(lj_type_is(x.out, "rep"));
    long long v = 0;
    CHECK(lj_get_int(x.out, "id", &v) && v == 11);
    CHECK(lj_get_int(x.out, "rc", &v) && v == 7);
    CHECK(strlen(x.out) < LINK_LINE_MAX);
    /* output after the command ends is discarded */
    link_node_print(&x.node, "late");
    CHECK_EQ(x.node.cap_len, strlen(x.node.cap));
}

static void test_node_hello_timing(void)
{
    nx_t x;
    nx_init(&x);
    CHECK(link_node_hello_due(&x.node, 0));
    CHECK_EQ(x.writes, 1);
    CHECK(lj_type_is(x.out, "hello"));
    CHECK(strstr(x.out, "\"v\":1") != NULL);
    CHECK(!link_node_hello_due(&x.node, 4999));
    CHECK_EQ(x.writes, 1);
    CHECK(link_node_hello_due(&x.node, 5000));
    CHECK_EQ(x.writes, 2);
}

static void test_node_hb(void)
{
    nx_t x;
    nx_init(&x);
    CHECK(!link_node_cm5_up(&x.node, 100));
    link_node_on_line(&x.node, "{\"t\":\"hb\",\"seq\":1}", 1000);
    CHECK(link_node_cm5_up(&x.node, 3999));
    CHECK(!link_node_cm5_up(&x.node, 4000));
    CHECK_EQ(x.writes, 0);
}

static void test_node_garbage_ignored(void)
{
    nx_t x;
    nx_init(&x);
    link_node_on_line(&x.node, "xx", 10);
    link_node_on_line(&x.node, "", 10);
    link_node_on_line(&x.node, "{\"t\":\"cmd\"}", 10);
    CHECK_EQ(x.writes, 0);
}

const test_case_t tests_link[] = {
    { "status roundtrip",   test_status_roundtrip },
    { "status golden",      test_status_golden },
    { "status bad",         test_status_bad },
    { "status enum range",  test_status_encode_bad_enum },
    { "cfg roundtrip",      test_cfg_roundtrip },
    { "cfg invalid",        test_cfg_invalid_rejected },
    { "node cmd reply",     test_node_cmd_reply },
    { "node unknown cmd",   test_node_unknown_cmd },
    { "node capture trunc", test_node_capture_truncation },
    { "node hello timing",  test_node_hello_timing },
    { "node hb",            test_node_hb },
    { "node garbage",       test_node_garbage_ignored },
    { NULL, NULL }
};
