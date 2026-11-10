#include <stdio.h>
#include <string.h>

#include "check.h"
#include "cooler_cfg.h"
#include "tests.h"

static cooler_cfg_t defaults(void)
{
    cooler_cfg_t c;
    memset(&c, 0xA5, sizeof c);
    cooler_cfg_defaults(&c);
    return c;
}

/* Pins the literal default values on purpose: a change to a default must be a
 * deliberate edit here too, not something that slips through the macros. */
static void test_defaults(void)
{
    cooler_cfg_t c = defaults();
    CHECK_EQ(c.cool_max, 40);
    CHECK_EQ(c.hot_min, 70);
    CHECK_EQ(c.too_hot_min, 85);
    CHECK_EQ(c.pump_on, 50);
    CHECK_EQ(c.pump_off, 42);
    CHECK_EQ(c.fan_on, 65);
    CHECK_EQ(c.fan_off, 55);
    CHECK_EQ(c.min_valid, -40);
    CHECK_EQ(c.max_valid, 240);
    CHECK_EQ(c.gauge_max, 120);
    CHECK_EQ(c.cob_id, 0x281);
    CHECK_EQ(c.temp_offset, 0);
    CHECK_EQ(c.heatsink_offset, 2);
    CHECK_EQ(c.can_bitrate, 250000);
    CHECK_EQ(c.stale_ms, 2000);
    CHECK_EQ(c.boot_grace_ms, 60000);
    CHECK_EQ(c.override_ms, 600000);
    CHECK_EQ(c.ack_ms, 60000);
    CHECK_EQ(c.clear_holdoff_ms, 5000);
    CHECK(cooler_cfg_validate(&c) == NULL);
}

/* Each case mutates one field of the defaults and expects a rejection. */
#define REJECT(field, val) do {                                   \
        cooler_cfg_t rc_ = defaults();                              \
        rc_.field = (val);                                          \
        CHECK(cooler_cfg_validate(&rc_) != NULL);                   \
    } while (0)
#define ACCEPT(field, val) do {                                   \
        cooler_cfg_t rc_ = defaults();                              \
        rc_.field = (val);                                          \
        CHECK(cooler_cfg_validate(&rc_) == NULL);                   \
    } while (0)

static void test_validate_bands(void)
{
    REJECT(cool_max, 70);            /* == hot_min */
    REJECT(cool_max, 71);
    ACCEPT(cool_max, 69);
    REJECT(hot_min, 40);             /* == cool_max */
    REJECT(hot_min, 85);             /* == too_hot_min */
    ACCEPT(hot_min, 84);
    REJECT(too_hot_min, 70);
    ACCEPT(too_hot_min, 120);        /* == gauge_max is fine */
    REJECT(too_hot_min, 121);        /* above gauge_max */
}

static void test_validate_hysteresis(void)
{
    REJECT(pump_off, 50);            /* == pump_on */
    REJECT(pump_off, 51);
    ACCEPT(pump_off, 49);
    REJECT(pump_on, 42);
    REJECT(fan_off, 65);
    ACCEPT(fan_off, 64);
    REJECT(fan_on, 55);
    ACCEPT(fan_on, 56);
}

static void test_validate_limits(void)
{
    REJECT(min_valid, 240);          /* >= max_valid */
    REJECT(min_valid, -50);
    ACCEPT(min_valid, -49);
    REJECT(max_valid, -40);
    REJECT(max_valid, 250);
    ACCEPT(max_valid, 249);
    REJECT(gauge_max, 0);
    REJECT(gauge_max, -5);
    REJECT(gauge_max, 251);
    {
        cooler_cfg_t c = defaults();
        c.gauge_max = 250;
        CHECK(cooler_cfg_validate(&c) == NULL);
    }
    REJECT(gauge_max, 84);           /* below too_hot_min */
}

/* A threshold above too_hot_min (or too_hot_min above max_valid) would make cooling start
 * only via TOO_HOT, or never: each is rejected with a message naming the keys. */
static void test_validate_cooling_reachable(void)
{
    cooler_cfg_t c = defaults();
    const char *m;

    ACCEPT(pump_on, 85);             /* == too_hot_min is fine */
    REJECT(pump_on, 86);
    c = defaults();
    c.pump_on = 86;
    m = cooler_cfg_validate(&c);
    CHECK(m && strstr(m, "pump_on") && strstr(m, "too_hot_min"));

    ACCEPT(fan_on, 85);
    REJECT(fan_on, 86);
    c = defaults();
    c.fan_on = 86;
    m = cooler_cfg_validate(&c);
    CHECK(m && strstr(m, "fan_on") && strstr(m, "too_hot_min"));

    ACCEPT(max_valid, 85);           /* == too_hot_min */
    REJECT(max_valid, 84);
    c = defaults();
    c.max_valid = 84;
    m = cooler_cfg_validate(&c);
    CHECK(m && strstr(m, "too_hot_min") && strstr(m, "max_valid"));

    /* through the setter, as the console does */
    c = defaults();
    const char *err = NULL;
    CHECK(!cooler_cfg_set(&c, "pump_on", "1000", &err));
    CHECK(err && strstr(err, "pump_on"));
    err = NULL;
    CHECK(!cooler_cfg_set(&c, "fan_on", "1000", &err));
    CHECK(err && strstr(err, "fan_on"));
    CHECK_EQ(c.pump_on, 50);
}

static void test_validate_can(void)
{
    ACCEPT(cob_id, 0x7FF);
    REJECT(cob_id, 0x800);
    ACCEPT(cob_id, 0);
    ACCEPT(can_bitrate, 0);
    ACCEPT(can_bitrate, 125000);
    ACCEPT(can_bitrate, 500000);
    ACCEPT(can_bitrate, 1000000);
    REJECT(can_bitrate, 300000);
    REJECT(can_bitrate, 1);
    REJECT(stale_ms, 249);
    ACCEPT(stale_ms, 250);
    ACCEPT(stale_ms, 60000);
    REJECT(stale_ms, 60001);
    ACCEPT(temp_offset, 6);          /* int16 at bytes 6..7 */
    REJECT(temp_offset, 7);          /* would run off an 8 byte frame */
    REJECT(temp_offset, -1);
    ACCEPT(heatsink_offset, -1);
    ACCEPT(heatsink_offset, 7);
    REJECT(heatsink_offset, 8);
    REJECT(heatsink_offset, -2);
}

static void test_set_ok(void)
{
    cooler_cfg_t c = defaults();
    const char *err = NULL;
    CHECK(cooler_cfg_set(&c, "pump_on", "55", &err));
    CHECK_EQ(c.pump_on, 55);
    CHECK(cooler_cfg_set(&c, "cob_id", "0x282", &err));
    CHECK_EQ(c.cob_id, 0x282);
    CHECK(cooler_cfg_set(&c, "cob_id", "0X316", &err));
    CHECK_EQ(c.cob_id, 0x316);
    CHECK(cooler_cfg_set(&c, "min_valid", "-45", &err));
    CHECK_EQ(c.min_valid, -45);
    CHECK(cooler_cfg_set(&c, "can_bitrate", "auto", &err));
    CHECK_EQ(c.can_bitrate, 0);
    CHECK(cooler_cfg_set(&c, "can_bitrate", "500000", &err));
    CHECK_EQ(c.can_bitrate, 500000);
    CHECK(cooler_cfg_set(&c, "heatsink_offset", "-1", &err));
    CHECK_EQ(c.heatsink_offset, -1);
    CHECK(cooler_cfg_set(&c, "stale_ms", "0x7D0", &err));
    CHECK_EQ(c.stale_ms, 2000);
    CHECK(cooler_cfg_set(&c, "temp_offset", "4", NULL));    /* err may be NULL */
    CHECK_EQ(c.temp_offset, 4);
    CHECK(cooler_cfg_validate(&c) == NULL);
}

static void test_set_rejects_leave_cfg_untouched(void)
{
    cooler_cfg_t c = defaults();
    const cooler_cfg_t ref = defaults();
    const char *err;
    static const char *const bad[][2] = {
        { "cool_max", "80" },          /* breaks cool < hot */
        { "pump_on", "40" },           /* breaks off < on */
        { "bogus", "1" },              /* unknown key */
        { "pump_on", "abc" },
        { "pump_on", "12x" },
        { "pump_on", "" },
        { "pump_on", "0x" },
        { "pump_on", "40000" },        /* does not fit int16 */
        { "pump_on", "99999999999999999999" },
        { "stale_ms", "-5" },
        { "stale_ms", "100" },
        { "can_bitrate", "autox" },
        { "can_bitrate", "300000" },
        { "cob_id", "0x800" },
        { "temp_offset", "300" },      /* does not fit int8 */
        { "temp_offset", "7" },
        { "auto", "1" },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err = NULL;
        CHECK(!cooler_cfg_set(&c, bad[i][0], bad[i][1], &err));
        CHECK(err != NULL);
        CHECK(memcmp(&c, &ref, sizeof c) == 0);
    }
    CHECK(!cooler_cfg_set(&c, "pump_on", "40", NULL));      /* err may be NULL */
    CHECK(memcmp(&c, &ref, sizeof c) == 0);
    /* "auto" is only for the bitrate */
    CHECK(!cooler_cfg_set(&c, "stale_ms", "auto", &err));
    CHECK(memcmp(&c, &ref, sizeof c) == 0);
}

static void test_format(void)
{
    cooler_cfg_t c = defaults();
    char buf[32];
    CHECK(cooler_cfg_format(&c, "pump_on", buf, sizeof buf));
    CHECK(strcmp(buf, "50") == 0);
    CHECK(cooler_cfg_format(&c, "min_valid", buf, sizeof buf));
    CHECK(strcmp(buf, "-40") == 0);
    CHECK(cooler_cfg_format(&c, "cob_id", buf, sizeof buf));
    CHECK(strcmp(buf, "0x281") == 0);
    CHECK(cooler_cfg_format(&c, "can_bitrate", buf, sizeof buf));
    CHECK(strcmp(buf, "250000") == 0);
    c.can_bitrate = 0;
    CHECK(cooler_cfg_format(&c, "can_bitrate", buf, sizeof buf));
    CHECK(strcmp(buf, "auto") == 0);
    CHECK(cooler_cfg_format(&c, "heatsink_offset", buf, sizeof buf));
    CHECK(strcmp(buf, "2") == 0);
    CHECK(!cooler_cfg_format(&c, "nope", buf, sizeof buf));
    CHECK(!cooler_cfg_format(&c, "cob_id", buf, 3));        /* too small */
}

typedef struct { int n; char keys[32][24]; char vals[32][24]; } seen_t;

static void collect(const char *key, const char *val, void *ctx)
{
    seen_t *s = ctx;
    if (s->n < 32) {
        snprintf(s->keys[s->n], sizeof s->keys[0], "%s", key);
        snprintf(s->vals[s->n], sizeof s->vals[0], "%s", val);
    }
    s->n++;
}

static void test_foreach_roundtrip(void)
{
    cooler_cfg_t c = defaults();
    seen_t seen;
    memset(&seen, 0, sizeof seen);
    c.fan_on = 70;
    c.can_bitrate = 0;
    c.cob_id = 0x316;
    cooler_cfg_foreach(&c, collect, &seen);
    CHECK_EQ(seen.n, 19);

    /* Feeding every key/value back into a fresh config reproduces it. */
    cooler_cfg_t d = defaults();
    for (int i = 0; i < seen.n && i < 32; i++) {
        const char *err = NULL;
        CHECK(cooler_cfg_set(&d, seen.keys[i], seen.vals[i], &err));
    }
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* key names are unique */
    for (int i = 0; i < seen.n && i < 32; i++) {
        for (int j = i + 1; j < seen.n && j < 32; j++) {
            CHECK(strcmp(seen.keys[i], seen.keys[j]) != 0);
        }
    }
}

static void test_boot_grace_cfg(void)
{
    cooler_cfg_t c = defaults();
    const char *err = NULL;
    char buf[32];
    CHECK(cooler_cfg_set(&c, "boot_grace_ms", "0", &err));
    CHECK_EQ(c.boot_grace_ms, 0);
    CHECK(cooler_cfg_set(&c, "boot_grace_ms", "600000", &err));
    CHECK_EQ(c.boot_grace_ms, 600000);
    CHECK(cooler_cfg_format(&c, "boot_grace_ms", buf, sizeof buf));
    CHECK(strcmp(buf, "600000") == 0);
    CHECK(!cooler_cfg_set(&c, "boot_grace_ms", "600001", &err));
    CHECK(err != NULL);
    CHECK_EQ(c.boot_grace_ms, 600000);               /* untouched */
    CHECK(!cooler_cfg_set(&c, "boot_grace_ms", "-1", &err));
    CHECK(!cooler_cfg_set(&c, "boot_grace_ms", "abc", &err));
    c.boot_grace_ms = 600001;                        /* e.g. a bad NVS value */
    CHECK(cooler_cfg_validate(&c) != NULL);
}

const test_case_t tests_cfg[] = {
    { "defaults",                   test_defaults },
    { "boot_grace_ms",              test_boot_grace_cfg },
    { "validate bands",             test_validate_bands },
    { "validate hysteresis",        test_validate_hysteresis },
    { "validate limits",            test_validate_limits },
    { "validate cooling reachable", test_validate_cooling_reachable },
    { "validate can/offsets",       test_validate_can },
    { "set ok",                     test_set_ok },
    { "set rejects, cfg untouched", test_set_rejects_leave_cfg_untouched },
    { "format",                     test_format },
    { "foreach roundtrip",          test_foreach_roundtrip },
    { NULL, NULL }
};
