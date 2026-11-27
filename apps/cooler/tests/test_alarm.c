#include <string.h>

#include "alarm_state.h"
#include "esp32kit/check.h"
#include "tests.h"

typedef struct {
    cooler_cfg_t  cfg;
    alarm_state_t a;
} fx_t;

static void fx_init(fx_t *f)
{
    memset(f, 0, sizeof *f);
    cooler_cfg_defaults(&f->cfg);               /* ack 60000 */
    f->cfg.clear_holdoff_ms = 1000;             /* these tests are written around 1000 */
    alarm_state_init(&f->a, &f->cfg);
}

static cooler_status_t mk(cooler_src_t src, cooler_band_t band)
{
    cooler_status_t s;
    memset(&s, 0, sizeof s);
    s.src = src;
    s.band = band;
    s.have_valid = true;
    return s;
}

static void upd(fx_t *f, cooler_src_t src, cooler_band_t band, uint32_t now)
{
    cooler_status_t s = mk(src, band);
    alarm_state_update(&f->a, &s, now);
}

static void test_kinds_and_priority(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_OK, BAND_NORMAL, 0);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);
    CHECK(!alarm_state_blink_on(&f.a));
    CHECK(!alarm_state_acked(&f.a));

    /* data-loss kinds win over the band, whatever the last temperature was */
    const struct { cooler_src_t src; cooler_band_t band; alarm_kind_t want; } cases[] = {
        { SRC_BUS_OFF, BAND_TOO_HOT, ALARM_BUS_OFF },
        { SRC_BUS_OFF, BAND_COOL,    ALARM_BUS_OFF },
        { SRC_WAITING, BAND_NORMAL,  ALARM_NO_DATA },
        { SRC_STALE,   BAND_TOO_HOT, ALARM_NO_DATA },
        { SRC_FAULT,   BAND_TOO_HOT, ALARM_SENSOR_FAULT },
        { SRC_FAULT,   BAND_COOL,    ALARM_SENSOR_FAULT },
        { SRC_OK,      BAND_TOO_HOT, ALARM_TOO_HOT },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        fx_init(&f);
        upd(&f, cases[i].src, cases[i].band, 100);
        CHECK_EQ(alarm_state_kind(&f.a), cases[i].want);
    }
}

static void test_warn_hot(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_OK, BAND_HOT, 0);
    CHECK(alarm_state_warn_hot(&f.a));
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);           /* a warning, not an alarm */
    CHECK(!alarm_state_blink_on(&f.a));
    upd(&f, SRC_OK, BAND_NORMAL, 10);
    CHECK(!alarm_state_warn_hot(&f.a));
    upd(&f, SRC_OK, BAND_TOO_HOT, 20);
    CHECK(!alarm_state_warn_hot(&f.a));
    upd(&f, SRC_STALE, BAND_HOT, 30);                       /* no data: no warning either */
    CHECK(!alarm_state_warn_hot(&f.a));
}

static void test_blink_phase(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_OK, BAND_NORMAL, 12000);
    upd(&f, SRC_STALE, BAND_NORMAL, 12345);                 /* alarm begins here */
    CHECK(alarm_state_blink_on(&f.a));                      /* phase starts ON */
    const struct { uint32_t dt; bool on; } steps[] = {
        { 499, true }, { 500, false }, { 999, false }, { 1000, true },
        { 1499, true }, { 1500, false }, { 7001, true }, { 7499, true }, { 7500, false }, { 7600, false },
    };
    for (unsigned i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        upd(&f, SRC_STALE, BAND_NORMAL, 12345 + steps[i].dt);
        CHECK_EQ(alarm_state_blink_on(&f.a), steps[i].on);
    }
}

static void test_blink_phase_wraparound(void)
{
    fx_t f;
    fx_init(&f);
    const uint32_t t0 = UINT32_MAX - 200;
    upd(&f, SRC_FAULT, BAND_NORMAL, t0);
    CHECK(alarm_state_blink_on(&f.a));
    upd(&f, SRC_FAULT, BAND_NORMAL, t0 + 499);              /* wrapped */
    CHECK(alarm_state_blink_on(&f.a));
    upd(&f, SRC_FAULT, BAND_NORMAL, t0 + 500);
    CHECK(!alarm_state_blink_on(&f.a));
    upd(&f, SRC_FAULT, BAND_NORMAL, t0 + 1000);
    CHECK(alarm_state_blink_on(&f.a));
}

static void test_ack_and_expiry(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 1000);
    upd(&f, SRC_STALE, BAND_NORMAL, 2100);                  /* phase: 1100 -> off */
    alarm_state_ack(&f.a, 2100);
    CHECK(alarm_state_acked(&f.a));
    CHECK(!alarm_state_blink_on(&f.a));                     /* no flashing while acked */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);        /* the alarm itself stays */

    upd(&f, SRC_STALE, BAND_NORMAL, 2100 + 59999);
    CHECK(alarm_state_acked(&f.a));
    CHECK(!alarm_state_blink_on(&f.a));
    upd(&f, SRC_STALE, BAND_NORMAL, 2100 + 60000);          /* ack_ms elapsed */
    CHECK(!alarm_state_acked(&f.a));
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    /* blinking resumes on the original 1 Hz phase (started at 1000) */
    upd(&f, SRC_STALE, BAND_NORMAL, 1000 + 62000);
    CHECK(alarm_state_blink_on(&f.a));
    upd(&f, SRC_STALE, BAND_NORMAL, 1000 + 62500);
    CHECK(!alarm_state_blink_on(&f.a));

    /* ack_ms is read from the config */
    fx_init(&f);
    f.cfg.ack_ms = 3000;
    upd(&f, SRC_FAULT, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 0);
    upd(&f, SRC_FAULT, BAND_NORMAL, 2999);
    CHECK(alarm_state_acked(&f.a));
    upd(&f, SRC_FAULT, BAND_NORMAL, 3000);
    CHECK(!alarm_state_acked(&f.a));
}

static void test_ack_without_alarm_is_ignored(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_OK, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 10);
    CHECK(!alarm_state_acked(&f.a));
    upd(&f, SRC_STALE, BAND_NORMAL, 20);                    /* must not be born acked */
    CHECK(!alarm_state_acked(&f.a));
    CHECK(alarm_state_blink_on(&f.a));
}

static void test_new_kind_clears_ack(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 100);
    CHECK(alarm_state_acked(&f.a));

    upd(&f, SRC_FAULT, BAND_NORMAL, 5100);                  /* a different kind */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_SENSOR_FAULT);
    CHECK(!alarm_state_acked(&f.a));
    CHECK(alarm_state_blink_on(&f.a));                      /* phase restarts ON */
    upd(&f, SRC_FAULT, BAND_NORMAL, 5600);
    CHECK(!alarm_state_blink_on(&f.a));

    /* higher priority arriving over an acked lower one */
    fx_init(&f);
    upd(&f, SRC_OK, BAND_TOO_HOT, 0);
    alarm_state_ack(&f.a, 50);
    upd(&f, SRC_BUS_OFF, BAND_TOO_HOT, 4000);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_BUS_OFF);
    CHECK(!alarm_state_acked(&f.a));

    /* the same kind staying does not clear it */
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 100);
    upd(&f, SRC_WAITING, BAND_NORMAL, 200);                 /* waiting and stale are one kind */
    CHECK(alarm_state_acked(&f.a));
    upd(&f, SRC_STALE, BAND_TOO_HOT, 300);
    CHECK(alarm_state_acked(&f.a));
}

static void test_clear_holdoff(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 10);
    upd(&f, SRC_OK, BAND_NORMAL, 5000);                     /* condition gone */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    upd(&f, SRC_OK, BAND_NORMAL, 5999);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    CHECK(alarm_state_acked(&f.a));
    upd(&f, SRC_OK, BAND_NORMAL, 6000);                     /* absent for clear_holdoff_ms */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);
    CHECK(!alarm_state_acked(&f.a));
    CHECK(!alarm_state_blink_on(&f.a));

    /* it comes back: a fresh alarm, not acked, phase ON */
    upd(&f, SRC_STALE, BAND_NORMAL, 9000);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    CHECK(!alarm_state_acked(&f.a));
    CHECK(alarm_state_blink_on(&f.a));
}

static void test_flicker_keeps_alarm_and_ack(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 10);
    upd(&f, SRC_OK, BAND_NORMAL, 3000);                     /* gone ... */
    upd(&f, SRC_OK, BAND_NORMAL, 3500);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    upd(&f, SRC_STALE, BAND_NORMAL, 3999);                  /* ... back after < 1000 ms */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    CHECK(alarm_state_acked(&f.a));                         /* ack not reset */

    /* the hold-off restarts from the new absence, not the old one */
    upd(&f, SRC_OK, BAND_NORMAL, 4500);
    upd(&f, SRC_OK, BAND_NORMAL, 5400);                     /* 900 ms into the new absence */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NO_DATA);
    upd(&f, SRC_OK, BAND_NORMAL, 5500);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);

    /* blink phase continues through a flicker */
    fx_init(&f);
    upd(&f, SRC_FAULT, BAND_NORMAL, 0);
    upd(&f, SRC_OK, BAND_NORMAL, 400);
    upd(&f, SRC_OK, BAND_NORMAL, 600);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_SENSOR_FAULT);
    CHECK(!alarm_state_blink_on(&f.a));                     /* 600 ms into the cycle */
    upd(&f, SRC_FAULT, BAND_NORMAL, 1100);
    CHECK(alarm_state_blink_on(&f.a));
}

static void test_holdoff_zero_and_cfg(void)
{
    fx_t f;
    fx_init(&f);
    f.cfg.clear_holdoff_ms = 0;
    upd(&f, SRC_FAULT, BAND_NORMAL, 0);
    upd(&f, SRC_OK, BAND_NORMAL, 1);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);

    fx_init(&f);
    f.cfg.clear_holdoff_ms = 5000;
    upd(&f, SRC_FAULT, BAND_NORMAL, 0);
    upd(&f, SRC_OK, BAND_NORMAL, 10);
    upd(&f, SRC_OK, BAND_NORMAL, 5009);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_SENSOR_FAULT);
    upd(&f, SRC_OK, BAND_NORMAL, 5010);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);
}

static void test_other_kind_during_holdoff(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    alarm_state_ack(&f.a, 10);
    upd(&f, SRC_OK, BAND_NORMAL, 100);                      /* absent, hold-off running */
    upd(&f, SRC_FAULT, BAND_NORMAL, 500);                   /* a different kind appears */
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_SENSOR_FAULT);
    CHECK(!alarm_state_acked(&f.a));
}

static void test_blink_survives_2_31(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    /* continuous alarm, updated every 100 ms, across 2^31 ms and beyond */
    int on_after = 0, off_after = 0;
    for (uint64_t k = 0; k < (0x80000000ull / 100u) + 50u; k++) {
        upd(&f, SRC_STALE, BAND_NORMAL, (uint32_t)(k * 100u));
        if (k > 0x80000000ull / 100u) {
            if (alarm_state_blink_on(&f.a)) {
                on_after++;
            } else {
                off_after++;
            }
        }
    }
    CHECK(on_after > 0);
    CHECK(off_after > 0);
    /* a single jump of 2^31 ms between updates must not freeze it either */
    fx_init(&f);
    upd(&f, SRC_STALE, BAND_NORMAL, 0);
    int ons = 0;
    for (uint32_t k = 0; k < 10; k++) {
        upd(&f, SRC_STALE, BAND_NORMAL, 0x80000000u + k * 100u);
        ons += alarm_state_blink_on(&f.a) ? 1 : 0;
    }
    CHECK(ons > 0 && ons < 10);
}

static void test_cfg_invalid_alarm(void)
{
    fx_t f;
    fx_init(&f);
    upd(&f, SRC_CFG_INVALID, BAND_NORMAL, 0);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_CFG_INVALID);
    CHECK(alarm_state_blink_on(&f.a));
    CHECK(!alarm_state_warn_hot(&f.a));
    alarm_state_ack(&f.a, 100);
    CHECK(alarm_state_acked(&f.a));
    upd(&f, SRC_OK, BAND_NORMAL, 200);
    upd(&f, SRC_OK, BAND_NORMAL, 200 + f.cfg.clear_holdoff_ms);
    CHECK_EQ(alarm_state_kind(&f.a), ALARM_NONE);

    CHECK(strcmp(alarm_kind_text(ALARM_CFG_INVALID), "CONFIG INVALID") == 0);
    CHECK(strcmp(alarm_kind_text(ALARM_NO_DATA), "NO DATA") == 0);
    CHECK(strcmp(alarm_kind_text(ALARM_SENSOR_FAULT), "SENSOR FAULT") == 0);
    CHECK(strcmp(alarm_kind_text(ALARM_BUS_OFF), "BUS OFF") == 0);
    CHECK(strcmp(alarm_kind_text(ALARM_TOO_HOT), "TOO HOT") == 0);
    CHECK(strcmp(alarm_kind_text(ALARM_NONE), "") == 0);
}

const test_case_t tests_alarm[] = {
    { "kinds and priority",          test_kinds_and_priority },
    { "warn_hot",                    test_warn_hot },
    { "blink phase 1 Hz",            test_blink_phase },
    { "blink phase wrap-around",     test_blink_phase_wraparound },
    { "blink survives 2^31 ms",      test_blink_survives_2_31 },
    { "ack and expiry",              test_ack_and_expiry },
    { "ack without alarm",           test_ack_without_alarm_is_ignored },
    { "new kind clears ack",         test_new_kind_clears_ack },
    { "clear hold-off",              test_clear_holdoff },
    { "flicker keeps alarm + ack",   test_flicker_keeps_alarm_and_ack },
    { "hold-off from cfg",           test_holdoff_zero_and_cfg },
    { "other kind during hold-off",  test_other_kind_during_holdoff },
    { "config invalid alarm + text", test_cfg_invalid_alarm },
    { NULL, NULL }
};
