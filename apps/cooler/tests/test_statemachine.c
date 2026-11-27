/* cooler_t: bands, hysteresis, fail-safe, overrides. Pump and fan switch together, on the
 * pump thresholds (defaults 50/42). */
#include <string.h>

#include "alarm_state.h"
#include "esp32kit/check.h"
#include "cooler.h"
#include "tests.h"

typedef struct {
    cooler_cfg_t cfg;
    cooler_t     t;
} fx_t;

static void fx_init(fx_t *f, uint32_t now)
{
    memset(f, 0, sizeof *f);
    cooler_cfg_defaults(&f->cfg);
    f->cfg.boot_grace_ms = 0;   /* the older tests assume ON from boot; grace has its own tests */
    cooler_init(&f->t, &f->cfg, now);
}

/* Boot grace fixture: grace 10000 ms, stale 2000, hold-off 5000 (the defaults). */
#define GRACE 10000u
static void gx_init(fx_t *f, uint32_t now)
{
    memset(f, 0, sizeof *f);
    cooler_cfg_defaults(&f->cfg);
    f->cfg.boot_grace_ms = GRACE;
    cooler_init(&f->t, &f->cfg, now);
}

static void feed(fx_t *f, int16_t c, uint32_t now)
{
    sevcon_sample_t s = { c, true, 30 };
    cooler_on_sample(&f->t, &s, now);
}

static cooler_status_t st(fx_t *f, uint32_t now)
{
    cooler_status_t s;
    memset(&s, 0xA5, sizeof s);
    cooler_tick(&f->t, now);
    cooler_get_status(&f->t, now, &s);
    return s;
}

static cooler_band_t band_of(int16_t c)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, c, 100);
    return st(&f, 100).band;
}

static void test_boot_state(void)
{
    fx_t f;
    fx_init(&f, 5000);
    cooler_status_t s = st(&f, 5000);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.pump_on);
    CHECK(s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK_EQ(s.fan_ovr, OVR_AUTO);
    CHECK(!s.have_valid);
    CHECK_EQ(s.sample_count, 0);
    CHECK_EQ(s.sample_age_ms, UINT32_MAX);
    CHECK_EQ(s.valid_age_ms, UINT32_MAX);
    CHECK_EQ(s.pump_changed_ms, 5000);
    CHECK_EQ(s.fan_changed_ms, 5000);
    /* waiting stays waiting however long it takes, outputs stay on */
    s = st(&f, 5000 + 3600000u);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.pump_on && s.fan_on);
}

static void test_waiting_to_ok(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 1000);
    cooler_status_t s = st(&f, 1000);
    CHECK_EQ(s.src, SRC_OK);
    CHECK_EQ(s.motor_c, 30);
    CHECK(s.have_valid);
    CHECK(s.has_heatsink);
    CHECK_EQ(s.heatsink_c, 30);
    CHECK(!s.pump_on);
    CHECK(!s.fan_on);
    CHECK_EQ(s.pump_changed_ms, 1000);
    CHECK_EQ(s.fan_changed_ms, 1000);
    CHECK_EQ(s.sample_count, 1);
    CHECK_EQ(s.sample_age_ms, 0);
    s = st(&f, 1500);
    CHECK_EQ(s.sample_age_ms, 500);
    CHECK_EQ(s.valid_age_ms, 500);
}

static void test_band_edges(void)
{
    CHECK_EQ(band_of(-40), BAND_COOL);
    CHECK_EQ(band_of(39), BAND_COOL);
    CHECK_EQ(band_of(40), BAND_NORMAL);
    CHECK_EQ(band_of(69), BAND_NORMAL);
    CHECK_EQ(band_of(70), BAND_HOT);
    CHECK_EQ(band_of(84), BAND_HOT);
    CHECK_EQ(band_of(85), BAND_TOO_HOT);
    CHECK_EQ(band_of(240), BAND_TOO_HOT);
}

static void test_pump_hysteresis(void)
{
    fx_t f;
    fx_init(&f, 0);
    uint32_t now = 100;
    feed(&f, 30, now);
    CHECK(!st(&f, now).pump_on);
    const struct { int16_t c; bool pump; } steps[] = {
        { 41, false }, { 43, false }, { 49, false }, { 50, true },   /* rising: on at >= 50 */
        { 49, true }, { 43, true }, { 42, false },                   /* falling: off at <= 42 */
        { 43, false }, { 49, false }, { 50, true }, { 51, true },
        { 41, false },
    };
    for (unsigned i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        now += 100;
        feed(&f, steps[i].c, now);
        CHECK_EQ(st(&f, now).pump_on, steps[i].pump);
    }
}

/* There is no separate fan threshold: the fan follows the pump, always. */
static void test_outputs_move_together(void)
{
    fx_t f;
    fx_init(&f, 0);
    f.cfg.clear_holdoff_ms = 0;
    uint32_t now = 100;
    const int16_t temps[] = { 30, 45, 50, 49, 60, 65, 70, 84, 85, 90, 84, 55, 43, 42, 30,
                              250, 30, 55, 41, -50, 49 };
    for (unsigned i = 0; i < sizeof temps / sizeof temps[0]; i++) {
        now += 100;
        feed(&f, temps[i], now);
        cooler_status_t s = st(&f, now);
        CHECK_EQ(s.fan_on, s.pump_on);
        CHECK_EQ(s.fan_changed_ms, s.pump_changed_ms);
        CHECK_EQ(s.fan_ovr, s.pump_ovr);
    }
    /* the old fan points (65/55) mean nothing: 49 stays off, 43 stays on */
    feed(&f, 30, now += 100);
    feed(&f, 49, now += 100);
    CHECK(!st(&f, now).fan_on);
    feed(&f, 50, now += 100);
    feed(&f, 43, now += 100);
    cooler_status_t s = st(&f, now);
    CHECK(s.fan_on && s.pump_on);
    feed(&f, 42, now += 100);
    s = st(&f, now);
    CHECK(!s.fan_on && !s.pump_on);
}

static void test_sawtooth_never_toggles(void)
{
    fx_t f;
    fx_init(&f, 0);
    uint32_t now = 100;
    feed(&f, 30, now);                     /* both OFF */
    cooler_status_t base = st(&f, now);
    for (int i = 0; i < 200; i++) {
        now += 100;
        feed(&f, (int16_t)((i & 1) ? 43 : 49), now);     /* inside pump [42,50] */
        cooler_status_t s = st(&f, now);
        CHECK(!s.pump_on);
        CHECK_EQ(s.pump_changed_ms, base.pump_changed_ms);
    }
    now += 100;
    feed(&f, 50, now);                     /* pump ON now */
    cooler_status_t on = st(&f, now);
    CHECK(on.pump_on);
    for (int i = 0; i < 200; i++) {
        now += 100;
        feed(&f, (int16_t)((i & 1) ? 43 : 49), now);
        cooler_status_t s = st(&f, now);
        CHECK(s.pump_on);
        CHECK_EQ(s.pump_changed_ms, on.pump_changed_ms);
    }
    CHECK(st(&f, now).fan_on);
}

static void test_stale_boundary_and_recovery(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 1000);
    CHECK_EQ(st(&f, 1000).src, SRC_OK);
    cooler_status_t s = st(&f, 2999);               /* age 1999 < stale_ms */
    CHECK_EQ(s.src, SRC_OK);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, 3000);                               /* age == stale_ms: stale (>=) */
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_changed_ms, 3000);
    CHECK_EQ(s.motor_c, 30);                        /* last value is still reported */
    s = st(&f, 9000);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK_EQ(s.sample_age_ms, 8000);

    feed(&f, 30, 9100);                             /* recovery from a cool reading */
    s = st(&f, 9100);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);                   /* held ON for clear_holdoff_ms */
    feed(&f, 30, 14100);
    s = st(&f, 14100);
    CHECK(!s.pump_on && !s.fan_on);
}

static void test_stale_recovery_reevaluates(void)
{
    fx_t f;
    fx_init(&f, 0);
    f.cfg.clear_holdoff_ms = 0;                     /* hold-off has its own tests */
    feed(&f, 30, 100);                              /* both off */
    st(&f, 100);
    st(&f, 5000);                                   /* stale: both on */

    feed(&f, 45, 5100);                             /* pump: between off/on -> toward ON */
    cooler_status_t s = st(&f, 5100);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);
    feed(&f, 42, 5200);                             /* <= off */
    s = st(&f, 5200);
    CHECK(!s.pump_on && !s.fan_on);

    st(&f, 20000);
    feed(&f, 20, 20100);
    s = st(&f, 20100);
    CHECK(!s.pump_on && !s.fan_on);
}

static void test_fault_values(void)
{
    const int16_t bad[] = { -50, 250, -41, 241, -1000, 1000 };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fx_t f;
        fx_init(&f, 0);
        f.cfg.clear_holdoff_ms = 0;                 /* hold-off has its own tests */
        feed(&f, 30, 100);                          /* healthy first: outputs off */
        CHECK(!st(&f, 100).pump_on);
        feed(&f, bad[i], 200);
        cooler_status_t s = st(&f, 200);
        CHECK_EQ(s.src, SRC_FAULT);
        CHECK(s.pump_on && s.fan_on);
        CHECK_EQ(s.motor_c, 30);                    /* last valid is retained */
        CHECK_EQ(s.sample_age_ms, 0);               /* a faulted sample is "received" */
        CHECK_EQ(s.valid_age_ms, 100);
        feed(&f, 30, 300);                          /* recovery */
        s = st(&f, 300);
        CHECK_EQ(s.src, SRC_OK);
        CHECK(!s.pump_on && !s.fan_on);
    }
}

static void test_fault_edges_valid(void)
{
    const int16_t ok[] = { -40, 240, 0 };            /* min_valid, max_valid */
    for (unsigned i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        fx_t f;
        fx_init(&f, 0);
        feed(&f, ok[i], 100);
        CHECK_EQ(st(&f, 100).src, SRC_OK);
    }
    /* configurable window */
    fx_t f;
    fx_init(&f, 0);
    f.cfg.min_valid = -10;
    f.cfg.max_valid = 150;
    feed(&f, -10, 100);
    CHECK_EQ(st(&f, 100).src, SRC_OK);
    feed(&f, -11, 200);
    CHECK_EQ(st(&f, 200).src, SRC_FAULT);
    feed(&f, 150, 300);
    CHECK_EQ(st(&f, 300).src, SRC_OK);
    feed(&f, 151, 400);
    CHECK_EQ(st(&f, 400).src, SRC_FAULT);
}

static void test_fault_then_stale(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 250, 1000);                            /* fault is the first sample ever */
    cooler_status_t s = st(&f, 1000);
    CHECK_EQ(s.src, SRC_FAULT);
    CHECK(!s.have_valid);
    CHECK(s.pump_on && s.fan_on);
    s = st(&f, 2999);
    CHECK_EQ(s.src, SRC_FAULT);                     /* faulted sample resets the stale timer */
    s = st(&f, 3000);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
}

static void test_bus_off(void)
{
    fx_t f;
    fx_init(&f, 0);
    f.cfg.clear_holdoff_ms = 0;                     /* hold-off has its own tests */
    feed(&f, 30, 100);
    CHECK(!st(&f, 100).pump_on);
    cooler_set_bus_off(&f.t, true, 200);
    cooler_status_t s = st(&f, 200);
    CHECK_EQ(s.src, SRC_BUS_OFF);
    CHECK(s.pump_on && s.fan_on);
    feed(&f, 30, 300);                              /* a sample while bus off changes nothing */
    s = st(&f, 300);
    CHECK_EQ(s.src, SRC_BUS_OFF);
    CHECK(s.pump_on && s.fan_on);
    cooler_set_bus_off(&f.t, false, 400);
    s = st(&f, 400);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(!s.pump_on && !s.fan_on);

    /* bus off lasting past the stale time -> stale after it clears, until a sample */
    cooler_set_bus_off(&f.t, true, 500);
    cooler_set_bus_off(&f.t, false, 5000);
    s = st(&f, 5000);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);

    /* bus off from boot, before any sample */
    fx_init(&f, 0);
    cooler_set_bus_off(&f.t, true, 10);
    CHECK_EQ(st(&f, 10).src, SRC_BUS_OFF);
}

static void test_override_basic(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 100);
    CHECK(!st(&f, 100).pump_on);

    CHECK(cooler_set_override(&f.t, OVR_ON, 200));
    cooler_status_t s = st(&f, 200);
    CHECK(s.pump_on && s.fan_on);                   /* one override for both */
    CHECK_EQ(s.pump_ovr, OVR_ON);
    CHECK_EQ(s.fan_ovr, OVR_ON);

    cooler_set_override(&f.t, OVR_AUTO, 300);
    s = st(&f, 300);
    CHECK(!s.pump_on && !s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);

    feed(&f, 70, 400);                              /* both want to run */
    s = st(&f, 400);
    CHECK(s.pump_on && s.fan_on);
    CHECK(cooler_set_override(&f.t, OVR_OFF, 400));
    feed(&f, 70, 450);
    s = st(&f, 450);
    CHECK(!s.pump_on && !s.fan_on);                 /* manual OFF holds while data is good */
    CHECK_EQ(s.pump_ovr, OVR_OFF);
    CHECK_EQ(s.fan_ovr, OVR_OFF);
}

static void test_override_expiry(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 70, 100);
    cooler_set_override(&f.t, OVR_OFF, 1000);
    uint32_t now;
    for (now = 1000; now < 1000 + 600000; now += 1000) {    /* keep data fresh */
        feed(&f, 70, now);
        cooler_status_t s = st(&f, now);
        CHECK(!s.pump_on);
        CHECK_EQ(s.pump_ovr, OVR_OFF);
    }
    feed(&f, 70, 600999);
    cooler_status_t s = st(&f, 600999);              /* 1 ms short of override_ms */
    CHECK(!s.pump_on);
    feed(&f, 70, 601000);
    s = st(&f, 601000);                              /* exactly override_ms */
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK(s.pump_on);

    /* ON expires back to the auto result (off at 30 degC) */
    fx_init(&f, 0);
    feed(&f, 30, 0);
    cooler_set_override(&f.t, OVR_ON, 0);
    for (now = 0; now < 600000; now += 1000) {
        feed(&f, 30, now);
        CHECK(st(&f, now).fan_on && st(&f, now).pump_on);
    }
    feed(&f, 30, 600000);
    s = st(&f, 600000);
    CHECK(!s.fan_on);
    CHECK_EQ(s.fan_ovr, OVR_AUTO);

    /* the time comes from cfg */
    fx_init(&f, 0);
    f.cfg.override_ms = 5000;
    feed(&f, 30, 0);
    cooler_set_override(&f.t, OVR_ON, 0);
    feed(&f, 30, 4999);
    CHECK(st(&f, 4999).fan_on);
    feed(&f, 30, 5000);
    CHECK(!st(&f, 5000).fan_on);
}

static void test_override_wraparound(void)
{
    fx_t f;
    const uint32_t base = UINT32_MAX - 1500;         /* ticks cross the wrap */
    fx_init(&f, base);
    feed(&f, 70, base);
    cooler_set_override(&f.t, OVR_OFF, base + 200);
    uint32_t now = base + 200;
    for (uint32_t i = 0; i < 599; i++) {
        now += 1000;
        feed(&f, 70, now);
        CHECK(!st(&f, now).pump_on);
    }
    CHECK(now < base);                               /* we did wrap */
    now += 1000;                                     /* base+200 + 600000 exactly */
    feed(&f, 70, now);
    cooler_status_t s = st(&f, now);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK(s.pump_on);

    /* stale across the wrap */
    fx_init(&f, 0);
    feed(&f, 30, UINT32_MAX - 999);
    CHECK_EQ(st(&f, UINT32_MAX - 999 + 1999).src, SRC_OK);    /* wraps to 999 */
    CHECK_EQ(st(&f, UINT32_MAX - 999 + 2000).src, SRC_STALE);

    /* an override set "in the future" of a tick (tick lags) does not expire */
    fx_init(&f, 1000);
    feed(&f, 70, 1000);
    cooler_set_override(&f.t, OVR_OFF, 1010);
    feed(&f, 70, 1005);
    CHECK_EQ(st(&f, 1005).pump_ovr, OVR_OFF);
}

/* No signal (fault, stale, bus off, no sample): the mode goes back to AUTO, which is ON.
 * The override is cancelled, not parked: it does not come back with the data. */
static void test_no_signal_cancels_override(void)
{
    fx_t f;
    fx_init(&f, 0);
    f.cfg.clear_holdoff_ms = 0;                     /* hold-off has its own tests */
    feed(&f, 30, 100);
    CHECK(cooler_set_override(&f.t, OVR_OFF, 100));
    CHECK(!st(&f, 100).pump_on);

    feed(&f, 250, 200);                              /* fault */
    cooler_status_t s = st(&f, 200);
    CHECK_EQ(s.src, SRC_FAULT);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK_EQ(s.fan_ovr, OVR_AUTO);

    feed(&f, 30, 300);                               /* data returns: AUTO decides (off at 30) */
    s = st(&f, 300);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK(!s.pump_on && !s.fan_on);

    /* a manual ON is cancelled as well: outputs stay ON, but in AUTO */
    CHECK(cooler_set_override(&f.t, OVR_ON, 400));
    s = st(&f, 2400);                                /* stale */
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    feed(&f, 30, 2500);
    s = st(&f, 2500);
    CHECK(!s.pump_on && !s.fan_on);                  /* the ON did not come back */

    /* bus off */
    CHECK(cooler_set_override(&f.t, OVR_OFF, 2600));
    cooler_set_bus_off(&f.t, true, 2700);
    s = st(&f, 2700);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
}

/* Without a signal only AUTO is accepted: manual ON and OFF are both refused. */
static void test_override_refused_without_signal(void)
{
    fx_t f;
    fx_init(&f, 0);                                  /* no grace, no sample: WAITING */
    CHECK(!cooler_set_override(&f.t, OVR_OFF, 10));
    CHECK(!cooler_set_override(&f.t, OVR_ON, 10));
    CHECK(cooler_set_override(&f.t, OVR_AUTO, 10));
    cooler_status_t s = st(&f, 10);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);

    feed(&f, 30, 100);                               /* stale */
    CHECK_EQ(st(&f, 2100).src, SRC_STALE);
    CHECK(!cooler_set_override(&f.t, OVR_OFF, 2100));
    CHECK(!cooler_set_override(&f.t, OVR_ON, 2100));

    feed(&f, 250, 2200);                             /* fault */
    CHECK(!cooler_set_override(&f.t, OVR_ON, 2200));

    feed(&f, 30, 2300);                              /* OK, but inside the recovery hold-off */
    CHECK_EQ(st(&f, 2300).src, SRC_OK);
    CHECK(!cooler_set_override(&f.t, OVR_OFF, 2300));
    feed(&f, 30, 7300);                              /* hold-off over: accepted */
    CHECK(cooler_set_override(&f.t, OVR_OFF, 7300));
    CHECK_EQ(st(&f, 7300).pump_ovr, OVR_OFF);

    cooler_set_bus_off(&f.t, true, 7400);
    CHECK(!cooler_set_override(&f.t, OVR_ON, 7400));
    CHECK(st(&f, 7400).pump_on);
}

static void test_min_max_tracking(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 250, 100);                              /* fault first: nothing tracked */
    cooler_status_t s = st(&f, 100);
    CHECK(!s.have_valid);
    feed(&f, 50, 200);
    feed(&f, 30, 300);
    feed(&f, 60, 400);
    feed(&f, 250, 500);
    feed(&f, -50, 600);
    feed(&f, 241, 700);
    feed(&f, -41, 800);
    s = st(&f, 800);
    CHECK_EQ(s.min_c, 30);
    CHECK_EQ(s.max_c, 60);
    CHECK_EQ(s.sample_count, 8);                     /* every received sample counts */
    CHECK_EQ(s.motor_c, 60);
    feed(&f, -5, 900);
    feed(&f, 100, 1000);
    s = st(&f, 1000);
    CHECK_EQ(s.min_c, -5);
    CHECK_EQ(s.max_c, 100);
}

static void test_cfg_change_at_runtime(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 35, 100);
    CHECK(!st(&f, 100).pump_on);                     /* 35 < 50 */
    f.cfg.pump_on = 35;
    f.cfg.pump_off = 30;
    cooler_tick(&f.t, 150);
    CHECK(st(&f, 150).pump_on);                      /* next tick sees new threshold */
    f.cfg.pump_off = 36;
    f.cfg.pump_on = 40;
    CHECK(!st(&f, 160).pump_on);
    f.cfg.stale_ms = 300;
    CHECK_EQ(st(&f, 300).src, SRC_OK);
    CHECK_EQ(st(&f, 400).src, SRC_STALE);
    f.cfg.cool_max = 30;
    f.cfg.stale_ms = 2000;
    CHECK_EQ(st(&f, 400).band, BAND_NORMAL);         /* 35 >= new cool_max */
}

static void test_change_times(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 1000);
    cooler_status_t s = st(&f, 1000);
    CHECK_EQ(s.pump_changed_ms, 1000);
    feed(&f, 52, 2000);
    s = st(&f, 2000);
    CHECK(s.pump_on);
    CHECK_EQ(s.pump_changed_ms, 2000);
    CHECK_EQ(s.fan_changed_ms, 2000);                /* the fan moves with the pump */
    feed(&f, 53, 2500);
    s = st(&f, 2500);
    CHECK_EQ(s.pump_changed_ms, 2000);
}

static void test_stale_survives_age_wrap(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 1000);
    CHECK_EQ(st(&f, 1000).src, SRC_OK);
    CHECK_EQ(st(&f, 3000).src, SRC_STALE);
    /* The signed age wraps after 2^31 ms: it must not bring the source back to OK. */
    const uint32_t steps[] = { 0x40000000u, 0x7FFFFFFFu, 0x80000000u, 0x80000000u + 1000u,
                               0xC0000000u, 0xFFFFFFFFu };
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        cooler_status_t s = st(&f, 1000u + steps[i]);
        CHECK_EQ(s.src, SRC_STALE);
        CHECK(s.pump_on);
        CHECK(s.fan_on);
    }
    /* only a new sample clears the latch */
    feed(&f, 30, 5000u);
    CHECK_EQ(st(&f, 5000u).src, SRC_OK);
}

/* Overheating (TOO_HOT with good data) forces both outputs ON; a manual OFF never wins. */
static void test_too_hot_cancels_off_override(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 84, 100);
    CHECK(cooler_set_override(&f.t, OVR_OFF, 100));
    cooler_status_t s = st(&f, 100);
    CHECK_EQ(s.band, BAND_HOT);
    CHECK(!s.pump_on && !s.fan_on);

    feed(&f, 85, 200);                               /* enters TOO_HOT */
    s = st(&f, 200);
    CHECK_EQ(s.band, BAND_TOO_HOT);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);                  /* the OFF was cancelled, not parked */
    CHECK_EQ(s.fan_ovr, OVR_AUTO);

    feed(&f, 84, 300);                               /* leaves TOO_HOT: hysteresis, not OFF */
    s = st(&f, 300);
    CHECK_EQ(s.band, BAND_HOT);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK(s.pump_on && s.fan_on);                    /* 84 > pump_off 42 and was on */

    /* an ON override survives entering TOO_HOT */
    fx_init(&f, 0);
    feed(&f, 60, 0);
    cooler_set_override(&f.t, OVR_ON, 0);
    feed(&f, 90, 100);
    s = st(&f, 100);
    CHECK_EQ(s.pump_ovr, OVR_ON);
    CHECK(s.pump_on && s.fan_on);
}

static void test_too_hot_rejects_off_override(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 90, 100);
    CHECK_EQ(st(&f, 100).band, BAND_TOO_HOT);
    CHECK(!cooler_set_override(&f.t, OVR_OFF, 100));
    cooler_status_t s = st(&f, 100);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
    CHECK_EQ(s.fan_ovr, OVR_AUTO);

    /* when it cools down the rejected OFF must not apply */
    feed(&f, 60, 200);
    s = st(&f, 200);
    CHECK(s.pump_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);

    /* ON and AUTO are accepted in TOO_HOT, OFF outside it too */
    feed(&f, 90, 300);
    CHECK(cooler_set_override(&f.t, OVR_ON, 300));
    CHECK(cooler_set_override(&f.t, OVR_AUTO, 300));
    feed(&f, 30, 400);
    CHECK(cooler_set_override(&f.t, OVR_OFF, 400));
}

static void test_too_hot_forces_on_with_high_thresholds(void)
{
    fx_t f;
    fx_init(&f, 0);
    f.cfg.pump_on = 85;                              /* valid: == too_hot_min */
    CHECK(cooler_cfg_validate(&f.cfg) == NULL);
    feed(&f, 30, 100);
    cooler_status_t s = st(&f, 100);
    CHECK(!s.pump_on && !s.fan_on);                  /* cool: both off */
    feed(&f, 85, 200);
    s = st(&f, 200);
    CHECK_EQ(s.band, BAND_TOO_HOT);
    CHECK(s.pump_on && s.fan_on);

    /* thresholds moved past too_hot_min at runtime make the config invalid
     * (CFG_INVALID path, not the TOO_HOT branch): both outputs still forced ON */
    fx_init(&f, 0);
    feed(&f, 30, 100);
    f.cfg.pump_on = 100;
    feed(&f, 90, 200);
    s = st(&f, 200);
    CHECK_EQ(s.band, BAND_TOO_HOT);
    CHECK(s.pump_on && s.fan_on);
}

/* After a stale/fault/bus-off/invalid-cfg spell the outputs stay ON until the source has
 * been continuously OK for clear_holdoff_ms (default 5000). */
static void test_default_holdoff_is_5000(void)
{
    fx_t f;
    fx_init(&f, 0);
    CHECK_EQ(f.cfg.clear_holdoff_ms, 5000);
}

static void test_recovery_holdoff_after_stale(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 1000);
    CHECK(!st(&f, 1000).pump_on);
    CHECK_EQ(st(&f, 3000).src, SRC_STALE);

    feed(&f, 30, 4000);                              /* clean recovery */
    cooler_status_t s = st(&f, 4000);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);                    /* hold-off running */
    feed(&f, 30, 8999);
    s = st(&f, 8999);
    CHECK(s.pump_on && s.fan_on);
    feed(&f, 30, 9000);                              /* 5000 ms after the first OK */
    s = st(&f, 9000);
    CHECK(!s.pump_on && !s.fan_on);
}

static void test_recovery_holdoff_after_fault_and_bus_off(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 0);
    feed(&f, 250, 1000);                             /* fault */
    CHECK_EQ(st(&f, 1000).src, SRC_FAULT);
    feed(&f, 30, 1500);
    CHECK(st(&f, 1500).pump_on);
    feed(&f, 30, 6499);
    CHECK(st(&f, 6499).pump_on);
    feed(&f, 30, 6500);
    CHECK(!st(&f, 6500).pump_on);

    cooler_set_bus_off(&f.t, true, 7000);
    CHECK(st(&f, 7000).pump_on);
    cooler_set_bus_off(&f.t, false, 7100);
    feed(&f, 30, 7100);
    CHECK(st(&f, 7100).pump_on);
    feed(&f, 30, 12099);
    CHECK(st(&f, 12099).pump_on);
    feed(&f, 30, 12100);
    CHECK(!st(&f, 12100).pump_on);

    /* an OFF override does not bypass the hold-off (the spell cancelled it anyway) */
    CHECK(cooler_set_override(&f.t, OVR_OFF, 12200));
    feed(&f, 250, 12300);
    feed(&f, 30, 12400);
    CHECK(!cooler_set_override(&f.t, OVR_OFF, 12400));
    cooler_status_t s = st(&f, 12400);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
}

static void test_fault_valid_alternation_does_not_chatter(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 0);
    int toggles = 0;
    bool prev = false;
    for (uint32_t i = 1; i <= 40; i++) {
        feed(&f, (i & 1u) ? 250 : 30, i * 250);
        const bool on = st(&f, i * 250).pump_on;
        if (i > 1 && on != prev) {
            toggles++;
        }
        prev = on;
    }
    CHECK_EQ(toggles, 0);
    CHECK(prev);
    CHECK(st(&f, 10000).fan_on);
}

static void test_holdoff_restarts_and_is_configurable(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 0);
    feed(&f, 250, 100);
    feed(&f, 30, 200);
    feed(&f, 30, 4000);
    feed(&f, 250, 4100);                             /* spell again: the run restarts */
    feed(&f, 30, 4200);
    feed(&f, 30, 9100);                              /* only 4900 ms of clean run */
    CHECK(st(&f, 9100).pump_on);
    feed(&f, 30, 9200);
    CHECK(!st(&f, 9200).pump_on);

    fx_init(&f, 0);
    f.cfg.clear_holdoff_ms = 0;
    feed(&f, 30, 0);
    feed(&f, 250, 100);
    CHECK(st(&f, 100).pump_on);
    feed(&f, 30, 200);
    CHECK(!st(&f, 200).pump_on);                     /* 0 = immediately */
}

/* An invalid configuration cannot be trusted to decide anything: outputs ON. */
static void test_invalid_cfg_forces_on(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 0);
    CHECK(cooler_set_override(&f.t, OVR_ON, 0));
    CHECK(st(&f, 0).pump_on);

    f.cfg.pump_on = 30;                              /* pump_off 42 >= pump_on: invalid */
    feed(&f, 35, 100);
    cooler_status_t s = st(&f, 100);
    CHECK_EQ(s.src, SRC_CFG_INVALID);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);                  /* the ON override was cancelled */

    f.cfg.pump_on = 50;                              /* repaired */
    feed(&f, 30, 200);
    s = st(&f, 200);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);                    /* hold-off applies after it too */
    feed(&f, 30, 5200);
    s = st(&f, 5200);
    CHECK(!s.pump_on && !s.fan_on);                  /* AUTO, and the ON did not come back */

    /* invalid before the first sample as well */
    fx_init(&f, 0);
    f.cfg.pump_off = 60;                             /* >= pump_on: invalid */
    feed(&f, 30, 0);
    s = st(&f, 0);
    CHECK_EQ(s.src, SRC_CFG_INVALID);
    CHECK(s.pump_on && s.fan_on);
}

static void test_set_override_bounds(void)
{
    fx_t f;
    fx_init(&f, 0);
    feed(&f, 30, 100);
    const cooler_t before = f.t;
    CHECK(!cooler_set_override(&f.t, (cooler_ovr_t)3, 100));
    CHECK(!cooler_set_override(&f.t, (cooler_ovr_t)-1, 100));
    CHECK(!cooler_set_override(&f.t, (cooler_ovr_t)1000, 100));
    CHECK(memcmp(&before, &f.t, sizeof before) == 0);        /* nothing was touched */
    CHECK(cooler_set_override(&f.t, OVR_ON, 100));
}

static void test_grace_no_samples(void)
{
    fx_t f;
    gx_init(&f, 1000);
    cooler_status_t s = st(&f, 1000);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, 1000 + GRACE - 1);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, 1000 + GRACE);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    s = st(&f, 1000 + 10 * GRACE);                   /* stays latched */
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);

    alarm_state_t a;
    alarm_state_init(&a, &f.cfg);
    alarm_state_update(&a, &s, 1000 + 10 * GRACE);
    CHECK_EQ(alarm_state_kind(&a), ALARM_NO_DATA);
}

static void test_grace_zero(void)
{
    fx_t f;
    gx_init(&f, 0);
    f.cfg.boot_grace_ms = 0;
    cooler_init(&f.t, &f.cfg, 500);
    cooler_status_t s = st(&f, 500);
    CHECK_EQ(s.src, SRC_WAITING);                    /* exactly the pre-grace behaviour */
    CHECK(s.pump_on && s.fan_on);
    s = st(&f, 500 + 3600000u);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.pump_on && s.fan_on);
}

static void test_grace_cool_sample_then_stale(void)
{
    fx_t f;
    gx_init(&f, 0);
    feed(&f, 30, GRACE / 2);
    cooler_status_t s = st(&f, GRACE / 2);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(!s.pump_on && !s.fan_on);                  /* no hold-off: grace is not a spell */
    s = st(&f, GRACE / 2 + 1999);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, GRACE / 2 + 2000);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    /* a sample after that is a normal recovery, with the hold-off */
    feed(&f, 30, GRACE / 2 + 2100);
    s = st(&f, GRACE / 2 + 2100);
    CHECK(s.pump_on && s.fan_on);
}

static void test_grace_hot_sample(void)
{
    fx_t f;
    gx_init(&f, 0);
    feed(&f, 49, 100);
    cooler_status_t s = st(&f, 100);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(!s.pump_on && !s.fan_on);
    feed(&f, 50, 200);                               /* pump_on 50: both on */
    s = st(&f, 200);
    CHECK(s.pump_on && s.fan_on);
    /* between off and on: grace left the hysteresis state OFF */
    gx_init(&f, 0);
    feed(&f, 45, 100);
    s = st(&f, 100);
    CHECK(!s.pump_on && !s.fan_on);
}

static void test_grace_sample_after_expiry(void)
{
    fx_t f;
    gx_init(&f, 0);
    CHECK_EQ(st(&f, GRACE).src, SRC_STALE);
    feed(&f, 30, GRACE + 1000);
    cooler_status_t s = st(&f, GRACE + 1000);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);
    feed(&f, 30, GRACE + 1000 + 4999);
    s = st(&f, GRACE + 1000 + 4999);
    CHECK(s.pump_on && s.fan_on);
    feed(&f, 30, GRACE + 1000 + 5000);
    s = st(&f, GRACE + 1000 + 5000);
    CHECK(!s.pump_on && !s.fan_on);
}

static void test_grace_overrides(void)
{
    fx_t f;
    gx_init(&f, 0);
    CHECK(cooler_set_override(&f.t, OVR_ON, 100));
    cooler_status_t s = st(&f, 100);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.pump_on && s.fan_on);                    /* manual ON works in the grace */
    CHECK(cooler_set_override(&f.t, OVR_OFF, 200));
    s = st(&f, 200);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, GRACE);                               /* expiry beats a manual OFF */
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);                  /* and cancels it */
}

static void test_grace_bus_off_and_cfg_invalid(void)
{
    fx_t f;
    gx_init(&f, 0);
    cooler_set_bus_off(&f.t, true, 100);
    cooler_status_t s = st(&f, 100);
    CHECK_EQ(s.src, SRC_BUS_OFF);
    CHECK(s.pump_on && s.fan_on);
    CHECK(!s.in_grace);
    /* a real spell ends the grace: after it, still no sample means STALE, outputs ON */
    cooler_set_bus_off(&f.t, false, 200);
    s = st(&f, 200);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    CHECK(!s.in_grace);

    gx_init(&f, 0);
    f.cfg.pump_off = 60;                             /* invalid: >= pump_on */
    s = st(&f, 100);
    CHECK_EQ(s.src, SRC_CFG_INVALID);
    CHECK(s.pump_on && s.fan_on);
    f.cfg.pump_off = 42;
    s = st(&f, 200);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
}

static void test_grace_flapping_bus_never_off(void)
{
    fx_t f;
    gx_init(&f, 0);
    bool bus = false;
    for (uint32_t now = 100; now < GRACE / 2; now += 100) {
        bus = !bus;
        cooler_set_bus_off(&f.t, bus, now);
        cooler_status_t s = st(&f, now);
        CHECK(s.pump_on && s.fan_on);                /* never OFF, whichever way the bus flaps */
    }
}

static void test_grace_bus_off_then_sample_holdoff(void)
{
    fx_t f;
    gx_init(&f, 0);
    cooler_set_bus_off(&f.t, true, 100);
    cooler_set_bus_off(&f.t, false, 200);
    feed(&f, 30, 300);
    cooler_status_t s = st(&f, 300);
    CHECK_EQ(s.src, SRC_OK);
    CHECK(s.pump_on && s.fan_on);                    /* hold-off */
    feed(&f, 30, 5299);
    CHECK(st(&f, 5299).pump_on);
    feed(&f, 30, 5300);
    s = st(&f, 5300);
    CHECK(!s.pump_on && !s.fan_on);
}

static void test_grace_in_grace_flag(void)
{
    fx_t f;
    gx_init(&f, 0);
    CHECK(st(&f, 0).in_grace);
    CHECK(st(&f, GRACE - 1).in_grace);
    CHECK(!st(&f, GRACE).in_grace);
    gx_init(&f, 0);
    feed(&f, 30, 100);
    CHECK(!st(&f, 100).in_grace);
    f.cfg.boot_grace_ms = 0;                         /* no grace: WAITING, but not "in grace" */
    cooler_init(&f.t, &f.cfg, 0);
    CHECK(!st(&f, 0).in_grace);
}

static void test_grace_alarm_starts_at_expiry(void)
{
    fx_t f;
    gx_init(&f, 0);
    alarm_state_t a;
    alarm_state_init(&a, &f.cfg);
    cooler_status_t s = st(&f, GRACE - 1);
    alarm_state_update(&a, &s, GRACE - 1);
    CHECK_EQ(alarm_state_kind(&a), ALARM_NONE);      /* no alarm during grace */
    alarm_state_ack(&a, GRACE - 1);                  /* nothing to acknowledge */
    alarm_state_update(&a, &s, GRACE - 1);
    CHECK(!alarm_state_acked(&a));
    s = st(&f, GRACE);
    alarm_state_update(&a, &s, GRACE);
    CHECK_EQ(alarm_state_kind(&a), ALARM_NO_DATA);   /* fresh: unacked and blinking */
    CHECK(!alarm_state_acked(&a));
    CHECK(alarm_state_blink_on(&a));

    /* WAITING with grace 0 is still an alarm */
    gx_init(&f, 0);
    f.cfg.boot_grace_ms = 0;
    cooler_init(&f.t, &f.cfg, 0);
    alarm_state_init(&a, &f.cfg);
    s = st(&f, 0);
    alarm_state_update(&a, &s, 0);
    CHECK_EQ(alarm_state_kind(&a), ALARM_NO_DATA);
}

static void test_grace_runtime_zero(void)
{
    fx_t f;
    gx_init(&f, 0);
    CHECK(!st(&f, 100).pump_on);
    f.cfg.boot_grace_ms = 0;
    cooler_status_t s = st(&f, 200);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.pump_on && s.fan_on);
    CHECK(!s.in_grace);
}

static void test_grace_runtime_raised_after_expiry(void)
{
    fx_t f;
    gx_init(&f, 0);
    CHECK_EQ(st(&f, GRACE).src, SRC_STALE);
    f.cfg.boot_grace_ms = 10 * GRACE;
    cooler_status_t s = st(&f, GRACE + 1);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
    CHECK(!s.in_grace);
    /* and zeroing it after expiry keeps STALE, not WAITING */
    f.cfg.boot_grace_ms = 0;
    s = st(&f, GRACE + 2);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
}

static void test_grace_runtime_lowered(void)
{
    fx_t f;
    gx_init(&f, 0);
    CHECK_EQ(st(&f, 5000).src, SRC_WAITING);
    f.cfg.boot_grace_ms = 3000;                      /* already elapsed: expires now */
    cooler_status_t s = st(&f, 5001);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
}

static void test_grace_override_expiry(void)
{
    fx_t f;
    gx_init(&f, 0);
    f.cfg.override_ms = 1000;
    CHECK(cooler_set_override(&f.t, OVR_ON, 100));
    CHECK(st(&f, 1099).pump_on);
    cooler_status_t s = st(&f, 1100);                /* override over, still in grace */
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(!s.pump_on);
    CHECK_EQ(s.pump_ovr, OVR_AUTO);
}

static void test_grace_default_end_to_end(void)
{
    fx_t f;
    memset(&f, 0, sizeof f);
    cooler_cfg_defaults(&f.cfg);
    CHECK_EQ(f.cfg.boot_grace_ms, 60000);
    cooler_init(&f.t, &f.cfg, 0);
    cooler_status_t s = st(&f, 59999);
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(s.in_grace);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, 60000);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);
}

static void test_grace_wrap(void)
{
    fx_t f;
    const uint32_t t0 = UINT32_MAX - 4000u;          /* grace crosses the wrap */
    gx_init(&f, t0);
    cooler_status_t s = st(&f, t0 + GRACE - 1);      /* wrapped past 0 */
    CHECK_EQ(s.src, SRC_WAITING);
    CHECK(!s.pump_on && !s.fan_on);
    s = st(&f, t0 + GRACE);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(s.pump_on && s.fan_on);

    /* grace over is latched: a clock that comes round again cannot re-enter it. The
     * wrapped age would read as "in the future" (0), so only the latch prevents it. */
    s = st(&f, t0 + GRACE + 0xFFFFFFF0u);
    CHECK_EQ(s.src, SRC_STALE);
    CHECK(!s.in_grace);
    CHECK(s.pump_on && s.fan_on);
}

const test_case_t tests_cooler[] = {
    { "boot state",                  test_boot_state },
    { "waiting -> ok",               test_waiting_to_ok },
    { "band edges",                  test_band_edges },
    { "pump hysteresis",             test_pump_hysteresis },
    { "pump and fan move together",  test_outputs_move_together },
    { "sawtooth never toggles",      test_sawtooth_never_toggles },
    { "stale boundary + recovery",   test_stale_boundary_and_recovery },
    { "stale recovery re-evaluates", test_stale_recovery_reevaluates },
    { "fault values + recovery",     test_fault_values },
    { "fault window edges",          test_fault_edges_valid },
    { "fault then stale",            test_fault_then_stale },
    { "bus off",                     test_bus_off },
    { "override basic",              test_override_basic },
    { "override expiry",             test_override_expiry },
    { "override wrap-around",        test_override_wraparound },
    { "no signal cancels override",  test_no_signal_cancels_override },
    { "override refused w/o signal", test_override_refused_without_signal },
    { "min/max ignore faults",       test_min_max_tracking },
    { "cfg change at runtime",       test_cfg_change_at_runtime },
    { "output change times",         test_change_times },
    { "stale survives age wrap",     test_stale_survives_age_wrap },
    { "too hot cancels OFF override", test_too_hot_cancels_off_override },
    { "too hot rejects OFF override", test_too_hot_rejects_off_override },
    { "too hot forces ON",           test_too_hot_forces_on_with_high_thresholds },
    { "default hold-off 5000",       test_default_holdoff_is_5000 },
    { "recovery hold-off (stale)",   test_recovery_holdoff_after_stale },
    { "recovery hold-off (fault/bus)", test_recovery_holdoff_after_fault_and_bus_off },
    { "fault/valid no chatter",      test_fault_valid_alternation_does_not_chatter },
    { "hold-off restart + config",   test_holdoff_restarts_and_is_configurable },
    { "invalid cfg forces ON",       test_invalid_cfg_forces_on },
    { "set_override bounds",         test_set_override_bounds },
    { "grace: no samples",           test_grace_no_samples },
    { "grace: zero",                 test_grace_zero },
    { "grace: cool sample, stale",   test_grace_cool_sample_then_stale },
    { "grace: hot sample",           test_grace_hot_sample },
    { "grace: sample after expiry",  test_grace_sample_after_expiry },
    { "grace: overrides",            test_grace_overrides },
    { "grace: bus off, cfg invalid", test_grace_bus_off_and_cfg_invalid },
    { "grace: clock wrap",           test_grace_wrap },
    { "grace: flapping bus stays ON", test_grace_flapping_bus_never_off },
    { "grace: bus off then sample",  test_grace_bus_off_then_sample_holdoff },
    { "grace: in_grace flag",        test_grace_in_grace_flag },
    { "grace: alarm at expiry",      test_grace_alarm_starts_at_expiry },
    { "grace: runtime set to 0",     test_grace_runtime_zero },
    { "grace: runtime raised",       test_grace_runtime_raised_after_expiry },
    { "grace: runtime lowered",      test_grace_runtime_lowered },
    { "grace: override expiry",      test_grace_override_expiry },
    { "grace: default end to end",   test_grace_default_end_to_end },
    { NULL, NULL }
};
