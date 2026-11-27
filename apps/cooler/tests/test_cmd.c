#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "cooler_cmd.h"
#include "tests.h"

typedef struct {
    cooler_cfg_t     cfg;
    cooler_t         cooler;
    cooler_cmd_ctx_t ctx;
    char             out[4096];
    int              lines;
    uint32_t         now;
    int              persists;
    bool             persist_ok;
    cooler_cfg_t     persisted;
    const cmd_t     *tbl;
    size_t           n;
} fx_t;

static void sink(void *user, const char *s)
{
    fx_t *f = user;
    strncat(f->out, s, sizeof f->out - strlen(f->out) - 2);
    strcat(f->out, "\n");
    f->lines++;
}

static bool persist(const cooler_cfg_t *c, void *user)
{
    fx_t *f = user;
    f->persists++;
    f->persisted = *c;
    return f->persist_ok;
}

static uint32_t now_cb(void *user) { return ((fx_t *)user)->now; }

static void fx_init(fx_t *f, bool with_persist)
{
    memset(f, 0, sizeof *f);
    cooler_cfg_defaults(&f->cfg);
    f->cfg.boot_grace_ms = 0;   /* these tests assume the outputs are ON at boot */
    f->now = 1000;
    cooler_init(&f->cooler, &f->cfg, f->now);
    f->persist_ok = true;
    f->ctx.cfg = &f->cfg;
    f->ctx.cooler = &f->cooler;
    f->ctx.print = sink;
    f->ctx.persist = with_persist ? persist : NULL;
    f->ctx.now_ms = now_cb;
    f->ctx.user = f;
    f->tbl = cooler_cmd_bind(&f->ctx, &f->n);
}

static int run(fx_t *f, const char *line)
{
    char buf[128];
    snprintf(buf, sizeof buf, "%s", line);
    f->out[0] = '\0';
    f->lines = 0;
    return cmd_dispatch(f->tbl, f->n, buf);
}

static bool has(const fx_t *f, const char *s) { return strstr(f->out, s) != NULL; }

static void test_table(void)
{
    fx_t f;
    fx_init(&f, false);
    CHECK(f.tbl != NULL);
    CHECK_EQ(f.n, 3);
    CHECK_EQ(run(&f, "nonsense"), CMD_UNKNOWN);
}

static void test_cfg_show(void)
{
    fx_t f;
    fx_init(&f, false);
    CHECK_EQ(run(&f, "cfg show"), 0);
    CHECK_EQ(f.lines, 17);
    CHECK(has(&f, "cool_max=40\n"));
    CHECK(has(&f, "pump_on=50\n"));
    CHECK(has(&f, "cob_id=0x281\n"));
    CHECK(has(&f, "can_bitrate=250000\n"));
    CHECK(has(&f, "min_valid=-40\n"));
    CHECK(has(&f, "clear_holdoff_ms=5000\n"));
    CHECK(run(&f, "cfg") != 0);                         /* missing subcommand */
    CHECK(f.lines >= 1);                                /* with a usage line */
    CHECK(run(&f, "cfg frobnicate") != 0);
}

static void test_cfg_set_ok(void)
{
    fx_t f;
    fx_init(&f, true);
    CHECK_EQ(run(&f, "cfg set pump_on 55"), 0);
    CHECK_EQ(f.cfg.pump_on, 55);
    CHECK(has(&f, "pump_on=55"));
    CHECK_EQ(f.persists, 1);
    CHECK_EQ(f.persisted.pump_on, 55);

    CHECK_EQ(run(&f, "cfg set cob_id 0x282"), 0);
    CHECK_EQ(f.cfg.cob_id, 0x282);
    CHECK(has(&f, "cob_id=0x282"));
    CHECK_EQ(run(&f, "cfg set can_bitrate auto"), 0);
    CHECK_EQ(f.cfg.can_bitrate, 0);
    CHECK(has(&f, "can_bitrate=auto"));
    CHECK_EQ(f.persists, 3);
}

static void test_cfg_set_rejected(void)
{
    fx_t f;
    fx_init(&f, true);
    const cooler_cfg_t ref = f.cfg;

    CHECK(run(&f, "cfg set pump_on 40") != 0);           /* <= pump_off */
    CHECK(has(&f, "error"));
    CHECK(f.lines >= 1);
    CHECK(memcmp(&f.cfg, &ref, sizeof ref) == 0);
    CHECK_EQ(f.persists, 0);

    CHECK(run(&f, "cfg set bogus 1") != 0);
    CHECK(has(&f, "error"));
    CHECK(run(&f, "cfg set pump_on") != 0);              /* missing value */
    CHECK(has(&f, "usage"));
    CHECK(run(&f, "cfg set") != 0);
    CHECK(run(&f, "cfg set pump_on 1 2") != 0);          /* too many */
    CHECK(run(&f, "cfg set pump_on abc") != 0);
    CHECK(memcmp(&f.cfg, &ref, sizeof ref) == 0);
    CHECK_EQ(f.persists, 0);
}

static void test_cfg_persist_failure(void)
{
    fx_t f;
    fx_init(&f, true);
    f.persist_ok = false;
    CHECK(run(&f, "cfg set pump_on 55") != 0);
    CHECK(has(&f, "error"));
    CHECK(has(&f, "persist") || has(&f, "save"));
    CHECK_EQ(f.cfg.pump_on, 55);                         /* applied in RAM, reported unsaved */
}

static void test_cfg_set_without_persist_hook(void)
{
    fx_t f;
    fx_init(&f, false);
    CHECK_EQ(run(&f, "cfg set pump_on 70"), 0);
    CHECK_EQ(f.cfg.pump_on, 70);
    CHECK_EQ(run(&f, "cfg reset"), 0);
    CHECK_EQ(f.cfg.pump_on, 50);
    CHECK(run(&f, "cfg set fan_on 70") != 0);           /* gone: the fan follows the pump */
}

static void test_cfg_reset(void)
{
    fx_t f;
    fx_init(&f, true);
    cooler_cfg_t def;
    cooler_cfg_defaults(&def);
    CHECK_EQ(run(&f, "cfg set pump_on 55"), 0);
    CHECK_EQ(run(&f, "cfg set stale_ms 5000"), 0);
    CHECK_EQ(f.persists, 2);
    CHECK_EQ(run(&f, "cfg reset"), 0);
    CHECK(memcmp(&f.cfg, &def, sizeof def) == 0);
    CHECK_EQ(f.persists, 3);
    CHECK(memcmp(&f.persisted, &def, sizeof def) == 0);
    CHECK(f.lines >= 1);
}

static void test_out(void)
{
    fx_t f;
    fx_init(&f, false);
    sevcon_sample_t s = { 30, false, 0 };
    cooler_on_sample(&f.cooler, &s, f.now);
    cooler_tick(&f.cooler, f.now);

    CHECK_EQ(run(&f, "out on"), 0);
    CHECK_EQ(f.cooler.ovr, OVR_ON);
    CHECK_EQ(f.cooler.ovr_ms, 1000);
    CHECK(f.cooler.out);
    CHECK(has(&f, "ovr=on\n"));

    f.now = 2500;
    CHECK_EQ(run(&f, "out off"), 0);
    CHECK_EQ(f.cooler.ovr, OVR_OFF);
    CHECK_EQ(f.cooler.ovr_ms, 2500);                    /* timestamped with now_ms */
    CHECK(!f.cooler.out);

    CHECK_EQ(run(&f, "out auto"), 0);
    CHECK_EQ(f.cooler.ovr, OVR_AUTO);

    /* the older per-output form still works, and switches both */
    CHECK_EQ(run(&f, "out fan on"), 0);
    CHECK_EQ(f.cooler.ovr, OVR_ON);
    CHECK_EQ(run(&f, "out pump off"), 0);
    CHECK_EQ(f.cooler.ovr, OVR_OFF);

    CHECK(run(&f, "out maybe") != 0);
    CHECK(run(&f, "out pump maybe") != 0);
    CHECK(run(&f, "out valve on") != 0);
    CHECK(run(&f, "out on now") != 0);
    CHECK(run(&f, "out") != 0);
    CHECK(has(&f, "usage"));
    CHECK_EQ(f.cooler.ovr, OVR_OFF);                    /* failed commands changed nothing */
}

static void test_out_off_rejected_when_too_hot(void)
{
    fx_t f;
    fx_init(&f, false);
    sevcon_sample_t s = { 90, false, 0 };
    cooler_on_sample(&f.cooler, &s, f.now);

    CHECK(run(&f, "out off") != 0);
    CHECK(has(&f, "error"));
    CHECK(has(&f, "too hot"));
    CHECK_EQ(f.cooler.ovr, OVR_AUTO);
    CHECK(f.cooler.out);

    CHECK_EQ(run(&f, "out on"), 0);
    CHECK_EQ(run(&f, "out auto"), 0);

    f.now = 1100;                                   /* cooled down: OFF is fine again */
    s.motor_c = 30;
    cooler_on_sample(&f.cooler, &s, f.now);
    CHECK_EQ(run(&f, "out off"), 0);
    CHECK_EQ(f.cooler.ovr, OVR_OFF);
}

static void test_out_rejected_without_signal(void)
{
    fx_t f;
    fx_init(&f, false);
    sevcon_sample_t s = { 30, false, 0 };
    cooler_on_sample(&f.cooler, &s, f.now);
    f.now += 60000;                                 /* long past stale_ms: no signal */
    cooler_tick(&f.cooler, f.now);

    CHECK(run(&f, "out off") != 0);
    CHECK(has(&f, "no signal"));
    CHECK(run(&f, "out on") != 0);
    CHECK_EQ(f.cooler.ovr, OVR_AUTO);
    CHECK(f.cooler.out);
    CHECK_EQ(run(&f, "out auto"), 0);               /* AUTO is always accepted */
}

static void test_unbound_context(void)
{
    size_t n;
    const cmd_t *tbl = cooler_cmd_bind(NULL, &n);       /* no context: commands must refuse */
    char a[] = "status", b[] = "cfg show", c[] = "out on", d[] = "cfg reset";
    CHECK(cmd_dispatch(tbl, n, a) != 0);
    CHECK(cmd_dispatch(tbl, n, b) != 0);
    CHECK(cmd_dispatch(tbl, n, c) != 0);
    CHECK(cmd_dispatch(tbl, n, d) != 0);
}

static void test_status(void)
{
    fx_t f;
    fx_init(&f, false);

    CHECK_EQ(run(&f, "status"), 0);
    CHECK_EQ(f.lines, 15);
    CHECK(has(&f, "src=waiting\n"));
    CHECK(has(&f, "pump=on\n"));
    CHECK(has(&f, "fan=on\n"));
    CHECK(has(&f, "motor_c=none\n"));
    CHECK(has(&f, "samples=0\n"));

    sevcon_sample_t s = { 52, true, 31 };
    f.now = 1500;
    cooler_on_sample(&f.cooler, &s, f.now);
    f.now = 1700;
    cooler_set_override(&f.cooler, OVR_OFF, f.now);
    CHECK_EQ(run(&f, "status"), 0);
    CHECK_EQ(f.lines, 15);
    CHECK(has(&f, "src=ok\n"));
    CHECK(has(&f, "band=normal\n"));
    CHECK(has(&f, "motor_c=52\n"));
    CHECK(has(&f, "heatsink_c=31\n"));
    CHECK(has(&f, "pump=off\n"));                     /* both follow the one override */
    CHECK(has(&f, "fan=off\n"));
    CHECK(has(&f, "pump_ovr=off\n"));
    CHECK(has(&f, "fan_ovr=off\n"));
    CHECK(has(&f, "sample_age_ms=200\n"));
    CHECK(has(&f, "valid_age_ms=200\n"));
    CHECK(has(&f, "min_c=52\n"));
    CHECK(has(&f, "max_c=52\n"));
    CHECK(has(&f, "samples=1\n"));
    CHECK(has(&f, "pump_changed_ms="));
    CHECK(has(&f, "fan_changed_ms="));
}

const test_case_t tests_cmd[] = {
    { "table + unknown",          test_table },
    { "cfg show",                 test_cfg_show },
    { "cfg set ok + persist",     test_cfg_set_ok },
    { "cfg set rejected",         test_cfg_set_rejected },
    { "cfg persist failure",      test_cfg_persist_failure },
    { "no persist hook",          test_cfg_set_without_persist_hook },
    { "cfg reset",                test_cfg_reset },
    { "out",                      test_out },
    { "out off when too hot",     test_out_off_rejected_when_too_hot },
    { "out without signal",       test_out_rejected_without_signal },
    { "unbound context",          test_unbound_context },
    { "status",                   test_status },
    { NULL, NULL }
};
