#include "canrate_probe.h"
#include "esp32kit/check.h"
#include "tests.h"

/* Advance to the candidate `want` with a silent bus, returning the current time. */
static uint32_t seek(canrate_probe_t *p, uint32_t now, uint32_t want)
{
    int guard = 0;
    while (canrate_probe_rate(p) != want && guard++ < 10) {
        now += CANRATE_WINDOW_MS;
        canrate_probe_feed(p, 0, 0, now);
    }
    return now;
}

static void test_sequence(void)
{
    canrate_probe_t p;
    canrate_probe_init(&p, 0);
    CHECK_EQ(canrate_probe_rate(&p), 250000);
    CHECK(!canrate_probe_locked(&p));
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 500), 250000);     /* mid-window: stay */
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 999), 250000);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 1000), 500000);    /* window over */
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 1999), 500000);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 2000), 125000);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 3000), 250000);    /* cycles */
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 4000), 500000);
    CHECK(!canrate_probe_locked(&p));
}

static void test_lock_on_each(void)
{
    const uint32_t rates[] = { 250000, 500000, 125000 };
    for (unsigned i = 0; i < 3; i++) {
        canrate_probe_t p;
        canrate_probe_init(&p, 7000);
        uint32_t now = seek(&p, 7000, rates[i]);
        /* frames spread over several calls inside one window */
        CHECK_EQ(canrate_probe_feed(&p, 1, 0, now + 300), rates[i]);
        CHECK_EQ(canrate_probe_feed(&p, 1, 0, now + 600), rates[i]);
        CHECK(!canrate_probe_locked(&p));                    /* window not over yet */
        CHECK_EQ(canrate_probe_feed(&p, 1, 0, now + 1000), rates[i]);
        CHECK(canrate_probe_locked(&p));
        CHECK_EQ(canrate_probe_rate(&p), rates[i]);
    }
}

static void test_not_enough_frames(void)
{
    canrate_probe_t p;
    canrate_probe_init(&p, 0);
    CHECK_EQ(canrate_probe_feed(&p, 2, 0, 1000), 500000);    /* 2 frames: no lock */
    CHECK(!canrate_probe_locked(&p));
}

static void test_errors_prevent_lock(void)
{
    canrate_probe_t p;
    canrate_probe_init(&p, 0);
    CHECK_EQ(canrate_probe_feed(&p, 50, 1, 1000), 500000);
    CHECK(!canrate_probe_locked(&p));
    CHECK_EQ(canrate_probe_feed(&p, 100, 0, 1500), 500000);
    CHECK_EQ(canrate_probe_feed(&p, 0, 3, 2000), 125000);
    CHECK(!canrate_probe_locked(&p));
    /* errors in the window arrive in an earlier call than the frames */
    CHECK_EQ(canrate_probe_feed(&p, 0, 1, 2400), 125000);
    CHECK_EQ(canrate_probe_feed(&p, 10, 0, 3000), 250000);
    CHECK(!canrate_probe_locked(&p));
    /* counts do not leak across windows: a clean window afterwards locks */
    CHECK_EQ(canrate_probe_feed(&p, 5, 0, 4000), 250000);
    CHECK(canrate_probe_locked(&p));
}

static void test_quiet_bus_cycles_forever(void)
{
    canrate_probe_t p;
    canrate_probe_init(&p, 0);
    uint32_t now = 0;
    for (int i = 0; i < 300; i++) {
        now += CANRATE_WINDOW_MS;
        uint32_t r = canrate_probe_feed(&p, 0, 0, now);
        CHECK(!canrate_probe_locked(&p));
        const uint32_t want[] = { 500000, 125000, 250000 };
        CHECK_EQ(r, want[i % 3]);
    }
}

static void test_wraparound(void)
{
    canrate_probe_t p;
    const uint32_t start = UINT32_MAX - 1500;
    canrate_probe_init(&p, start);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, start + 999), 250000);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, start + 1000), 500000);   /* crosses 0 */
    CHECK_EQ(canrate_probe_feed(&p, 4, 0, start + 2000), 500000);
    CHECK(canrate_probe_locked(&p));
}

static void test_locked_stays_and_unlock(void)
{
    canrate_probe_t p;
    canrate_probe_init(&p, 0);
    canrate_probe_feed(&p, 3, 0, 1000);                      /* clean window: lock on 250k */
    CHECK(canrate_probe_locked(&p));
    CHECK_EQ(canrate_probe_rate(&p), 250000);

    /* silence and errors do not unlock by themselves */
    uint32_t now = 1000;
    for (int i = 0; i < 20; i++) {
        now += CANRATE_WINDOW_MS;
        CHECK_EQ(canrate_probe_feed(&p, 0, 100, now), 250000);
    }
    CHECK(canrate_probe_locked(&p));

    canrate_probe_unlock(&p, now);
    CHECK(!canrate_probe_locked(&p));
    CHECK_EQ(canrate_probe_rate(&p), 250000);                /* new window on the same rate */
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, now + 999), 250000);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, now + 1000), 500000);
    now += 1000;
    CHECK_EQ(canrate_probe_feed(&p, 3, 0, now + 1000), 500000);
    CHECK(canrate_probe_locked(&p));
}

static void test_unlock_when_not_locked_restarts_window(void)
{
    canrate_probe_t p;
    canrate_probe_init(&p, 0);
    canrate_probe_feed(&p, 0, 0, 900);
    canrate_probe_unlock(&p, 900);
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 1000), 250000);    /* window restarted at 900 */
    CHECK_EQ(canrate_probe_feed(&p, 0, 0, 1900), 500000);
}

const test_case_t tests_canrate[] = {
    { "sequence",                     test_sequence },
    { "lock on each candidate",       test_lock_on_each },
    { "too few frames",               test_not_enough_frames },
    { "errors prevent lock",          test_errors_prevent_lock },
    { "quiet bus cycles forever",     test_quiet_bus_cycles_forever },
    { "wrap-around",                  test_wraparound },
    { "locked stays, unlock",         test_locked_stays_and_unlock },
    { "unlock restarts window",       test_unlock_when_not_locked_restarts_window },
    { NULL, NULL }
};
