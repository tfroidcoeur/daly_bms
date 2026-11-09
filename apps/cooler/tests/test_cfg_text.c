/* cooler_cfg_text: serialise the config to "key=value\n" lines and read it back, all or nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "cooler_cfg_text.h"

int g_fail, g_checks;

typedef struct {
    int  n;
    char last[128];
} skips_t;

static void on_skip(const char *line, const char *why, void *ctx)
{
    skips_t *s = ctx;
    s->n++;
    snprintf(s->last, sizeof s->last, "%s: %s", line, why);
}

static cooler_cfg_t defaults(void)
{
    cooler_cfg_t c;
    cooler_cfg_defaults(&c);
    return c;
}

static bool is_defaults(const cooler_cfg_t *c)
{
    cooler_cfg_t d = defaults();
    return memcmp(c, &d, sizeof d) == 0;
}

static const char *const ALL[][2] = {
    {"cool_max", "30"}, {"hot_min", "60"}, {"too_hot_min", "90"},
    {"pump_on", "45"}, {"pump_off", "-5"}, {"fan_on", "62"}, {"fan_off", "52"},
    {"min_valid", "-45"}, {"max_valid", "200"}, {"gauge_max", "100"},
    {"cob_id", "0x182"}, {"temp_offset", "1"}, {"heatsink_offset", "-1"},
    {"can_bitrate", "auto"}, {"stale_ms", "3000"}, {"override_ms", "300000"},
    {"ack_ms", "30000"}, {"clear_holdoff_ms", "1000"},
};
#define NALL (sizeof ALL / sizeof ALL[0])

static void test_round_trip_every_key(void)
{
    cooler_cfg_t a = defaults();
    const char *err;
    for (size_t i = 0; i < NALL; i++) {
        CHECK(cooler_cfg_put(&a, ALL[i][0], ALL[i][1], &err));
    }
    CHECK(cooler_cfg_validate(&a) == NULL);

    char buf[640];
    CHECK(cooler_cfg_text_format(&a, buf, sizeof buf));
    CHECK(strncmp(buf, "defaults=", 9) == 0);
    CHECK(strstr(buf, "cob_id=0x182\n") != NULL);
    CHECK(strstr(buf, "can_bitrate=auto\n") != NULL);
    CHECK(strstr(buf, "heatsink_offset=-1\n") != NULL);
    CHECK(strstr(buf, "pump_off=-5\n") != NULL);
    size_t lines = 0;
    for (const char *p = buf; *p; p++) {
        lines += *p == '\n';
    }
    CHECK_EQ(lines, NALL + 1);                     /* every key, plus the fingerprint */

    cooler_cfg_t b = defaults();
    skips_t s = {0};
    cfg_load_result_t r = cooler_cfg_text_parse(&b, buf, on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(r.skipped, 0);
    CHECK(!r.defaults_changed);
    CHECK_EQ(s.n, 0);
    CHECK(memcmp(&a, &b, sizeof a) == 0);
}

static void test_all_default_is_empty(void)
{
    cooler_cfg_t a = defaults();
    char buf[16] = "xx";
    CHECK(cooler_cfg_text_format(&a, buf, sizeof buf));
    CHECK_EQ(strlen(buf), 0);
}

static void test_format_small_buffer(void)
{
    cooler_cfg_t a = defaults();
    const char *err;
    CHECK(cooler_cfg_set(&a, "fan_on", "70", &err));
    char buf[4];
    CHECK(!cooler_cfg_text_format(&a, buf, sizeof buf));
    CHECK(!cooler_cfg_text_format(&a, buf, 0));
}

static void test_whole_set_rejected(void)
{
    /* pump_on=30 would be fine with pump_off=20, but 5000 is out of range. */
    cooler_cfg_t c = defaults();
    c.fan_on = 1;                                  /* proves *out is overwritten */
    skips_t s = {0};
    cfg_load_result_t r =
        cooler_cfg_text_parse(&c, "pump_on=30\npump_off=5000\nhot_min=72\n", on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    CHECK(strstr(r.reason, "pump_off") != NULL);
    CHECK(is_defaults(&c));

    /* Every value in range, but the set is inconsistent. */
    c = defaults();
    r = cooler_cfg_text_parse(&c, "pump_on=30\n", on_skip, &s);   /* pump_off 42 >= 30 */
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    CHECK(is_defaults(&c));

    /* Consistent only together: either order. */
    c = defaults();
    r = cooler_cfg_text_parse(&c, "pump_off=20\npump_on=30\n", on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(c.pump_on, 30);
    CHECK_EQ(c.pump_off, 20);
}

static void test_unknown_and_malformed_skipped(void)
{
    cooler_cfg_t c = defaults();
    skips_t s = {0};
    cfg_load_result_t r =
        cooler_cfg_text_parse(&c, "bogus=1\nfan_on=70\nnoequals\n=5\n", on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(r.skipped, 3);
    CHECK_EQ(s.n, 3);
    CHECK_EQ(c.fan_on, 70);
}

static void test_duplicates_last_wins(void)
{
    cooler_cfg_t c = defaults();
    cfg_load_result_t r = cooler_cfg_text_parse(&c, "fan_on=70\nfan_on=68\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(c.fan_on, 68);
}

static void test_empty_value_and_spaces(void)
{
    cooler_cfg_t c = defaults();
    skips_t s = {0};
    cfg_load_result_t r = cooler_cfg_text_parse(&c, "fan_on=70\nhot_min=\n", on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);           /* known key, no value: bad value */
    CHECK(is_defaults(&c));

    r = cooler_cfg_text_parse(&c, "bogus=\n", on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);                 /* unknown key: skipped */
    CHECK_EQ(r.skipped, 1);

    /* Spaces and tabs around key and value are ignored. */
    c = defaults();
    r = cooler_cfg_text_parse(&c, "  fan_on = 70 \n\thot_min\t=\t72\t\n", on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(c.fan_on, 70);
    CHECK_EQ(c.hot_min, 72);
}

static void test_null_and_empty(void)
{
    cooler_cfg_t c = defaults();
    skips_t s = {0};
    CHECK_EQ(cooler_cfg_text_parse(&c, NULL, on_skip, &s).kind, CFG_LOAD_OK);
    CHECK_EQ(cooler_cfg_text_parse(&c, "", on_skip, &s).kind, CFG_LOAD_OK);
    CHECK_EQ(cooler_cfg_text_parse(&c, "\n\n\r\n", on_skip, NULL).kind, CFG_LOAD_OK);
    CHECK_EQ(s.n, 0);
    CHECK(is_defaults(&c));
}

static void test_no_trailing_newline_and_crlf(void)
{
    cooler_cfg_t c = defaults();
    CHECK_EQ(cooler_cfg_text_parse(&c, "fan_on=70\r\nhot_min=72", NULL, NULL).kind,
             CFG_LOAD_OK);
    CHECK_EQ(c.fan_on, 70);
    CHECK_EQ(c.hot_min, 72);
}

static void test_line_boundary(void)
{
    /* "fan_on=" is 7 chars; pad with spaces to 63 (kept) and 64 (too long). */
    char text[160];
    memset(text, ' ', sizeof text);
    memcpy(text, "fan_on=70", 9);
    text[63] = '\n';
    memcpy(text + 64, "hot_min=72", 10);
    memset(text + 74, ' ', 54);                    /* 64 chars in total */
    text[128] = '\n';
    text[129] = '\0';
    cooler_cfg_t c = defaults();
    skips_t s = {0};
    cfg_load_result_t r = cooler_cfg_text_parse(&c, text, on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(c.fan_on, 70);                        /* 63 characters: applied */
    CHECK_EQ(c.hot_min, 70);                       /* 64 characters: skipped */
    CHECK_EQ(r.skipped, 1);
    CHECK(strstr(s.last, "line too long") != NULL);
}

static void test_value_boundary(void)
{
    /* A value of 23 characters is read (and rejected as a number, as a known key);
     * 24 is too long. Both reject the set, with different reasons. */
    char v23[64], v24[64];
    snprintf(v23, sizeof v23, "fan_on=%s\n", "11111111111111111111111");
    snprintf(v24, sizeof v24, "fan_on=%s\n", "111111111111111111111111");
    cooler_cfg_t c = defaults();
    cfg_load_result_t r = cooler_cfg_text_parse(&c, v23, NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    CHECK(strstr(r.reason, "range") != NULL || strstr(r.reason, "number") != NULL);
    r = cooler_cfg_text_parse(&c, v24, NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_REJECTED);
    CHECK(strstr(r.reason, "too long") != NULL);

    /* 23 characters with a valid meaning: leading zeros; 24 of them are too long. */
    char ok23[64];
    snprintf(ok23, sizeof ok23, "fan_on=%023d\n", 70);
    r = cooler_cfg_text_parse(&c, ok23, NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(c.fan_on, 70);
    snprintf(ok23, sizeof ok23, "fan_on=%024d\n", 70);
    CHECK_EQ(cooler_cfg_text_parse(&c, ok23, NULL, NULL).kind, CFG_LOAD_REJECTED);

    /* An unknown key with an overlong value is merely skipped. */
    c = defaults();
    r = cooler_cfg_text_parse(&c, "bogus=111111111111111111111111\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK_EQ(r.skipped, 1);
}

static void test_hostile(void)
{
    const size_t n = 1024 * 1024;
    char *big = malloc(n + 1);
    CHECK(big != NULL);
    if (big) {
        memset(big, 'a', n);
        big[n] = '\0';
        cooler_cfg_t c = defaults();
        skips_t s = {0};
        cfg_load_result_t r = cooler_cfg_text_parse(&c, big, on_skip, &s);
        CHECK_EQ(r.kind, CFG_LOAD_OK);
        CHECK_EQ(r.skipped, 1);
        CHECK(is_defaults(&c));
        free(big);
    }

    char ctl[256];
    for (int i = 0; i < 255; i++) {
        ctl[i] = (char)(i + 1);
    }
    ctl[255] = '\0';
    cooler_cfg_t c = defaults();
    skips_t s = {0};
    cfg_load_result_t r = cooler_cfg_text_parse(&c, ctl, on_skip, &s);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    for (const char *p = s.last; *p; p++) {
        CHECK((unsigned char)*p >= 0x20 && (unsigned char)*p < 0x7F);
    }

    cooler_cfg_t d = defaults();
    r = cooler_cfg_text_parse(&d, "fan\x01_on=\x02\x7f\n\x01=\x03\n", on_skip, &s);
    CHECK(r.kind == CFG_LOAD_OK);
    CHECK(strstr(s.last, "\\x01") != NULL);
    for (const char *p = s.last; *p; p++) {
        CHECK((unsigned char)*p >= 0x20 && (unsigned char)*p < 0x7F);
    }
}

static void test_defaults_fingerprint(void)
{
    cooler_cfg_t a = defaults();
    const char *err;
    CHECK(cooler_cfg_set(&a, "fan_on", "70", &err));
    char buf[640];
    CHECK(cooler_cfg_text_format(&a, buf, sizeof buf));

    cooler_cfg_t c = defaults();
    CHECK(!cooler_cfg_text_parse(&c, buf, NULL, NULL).defaults_changed);

    /* Tamper with the fingerprint: the set is still applied, with the flag. */
    CHECK(strncmp(buf, "defaults=", 9) == 0);
    buf[9] = buf[9] == '0' ? '1' : '0';
    c = defaults();
    cfg_load_result_t r = cooler_cfg_text_parse(&c, buf, NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK(r.defaults_changed);
    CHECK_EQ(c.fan_on, 70);

    /* "defaults" never reaches put, and is not counted as skipped. */
    CHECK_EQ(r.skipped, 0);
    c = defaults();
    r = cooler_cfg_text_parse(&c, "defaults=zzz\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK(r.defaults_changed);
    CHECK_EQ(r.skipped, 0);
}

static void test_finish_and_missing_fingerprint(void)
{
    cooler_cfg_t c = defaults();
    cfg_load_result_t n = { CFG_LOAD_NONE, 0, false, false, {0} };
    cooler_cfg_load_finish(&n, &c);
    CHECK(!n.defaults_invalid);
    CHECK_EQ(n.reason[0], 0);

    cfg_load_result_t e = { CFG_LOAD_ERROR, 0, false, false, {0} };
    snprintf(e.reason, sizeof e.reason, "boom");
    cooler_cfg_load_finish(&e, &c);
    CHECK(!e.defaults_invalid);
    CHECK(strcmp(e.reason, "boom") == 0);

    /* Applied values and no fingerprint line: assume the defaults changed. */
    cfg_load_result_t r = cooler_cfg_text_parse(&c, "fan_on=70\n", NULL, NULL);
    CHECK_EQ(r.kind, CFG_LOAD_OK);
    CHECK(r.defaults_changed);
    CHECK_EQ(c.fan_on, 70);
    r = cooler_cfg_text_parse(&c, "", NULL, NULL);
    CHECK(!r.defaults_changed);
}

int main(void)
{
    test_finish_and_missing_fingerprint();
    test_round_trip_every_key();
    test_all_default_is_empty();
    test_format_small_buffer();
    test_whole_set_rejected();
    test_unknown_and_malformed_skipped();
    test_duplicates_last_wins();
    test_empty_value_and_spaces();
    test_null_and_empty();
    test_no_trailing_newline_and_crlf();
    test_line_boundary();
    test_value_boundary();
    test_hostile();
    test_defaults_fingerprint();
    printf("cfg_text: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
