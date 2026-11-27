/*
 * CM5 snapshot decoder: round trip against the golden fixtures, the bms link
 * message, the worst case size, and rejection of bad input.
 */
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "bms_decode.h"
#include "bms_link.h"
#include "link_line.h"
#include "link_proto.h"

int g_fail, g_checks;

static const snapshot_meta_t g_meta = { "3f9a0c27d1e84b56", "1.1.0", 41 };

static char g_file[SNAPSHOT_JSON_MAX + 1];
static char g_out[SNAPSHOT_JSON_MAX];

static size_t read_fixture(const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("  cannot open %s\n", path);
        return 0;
    }
    const size_t n = fread(g_file, 1, sizeof g_file - 1, f);
    fclose(f);
    g_file[n] = '\0';
    return n;
}

static void roundtrip(const char *name)
{
    system_model_t m;
    warning_set_t w;
    uint32_t up = 0;

    const size_t n = read_fixture(name);
    CHECK(n > 0);
    CHECK(bms_decode_snapshot(g_file, &m, &up));
    CHECK_EQ(up, 41);
    warnings_evaluate(&m, &w);
    const size_t len = snapshot_json_encode(&m, &w, &g_meta, g_out, sizeof g_out);
    CHECK_EQ(len, n);
    CHECK(strcmp(g_out, g_file) == 0);
}

static void test_fixture_roundtrip_normal(void)      { roundtrip("normal.json"); }
static void test_fixture_roundtrip_offline(void)     { roundtrip("offline.json"); }
static void test_fixture_roundtrip_weak_cell(void)   { roundtrip("weak-cell.json"); }
static void test_fixture_roundtrip_all_offline(void) { roundtrip("all-offline.json"); }

static void test_offline_pack_bare(void)
{
    system_model_t m;
    read_fixture("offline.json");
    CHECK(bms_decode_snapshot(g_file, &m, NULL));
    CHECK(!m.pack[2].online);
    CHECK_EQ(m.pack[2].addr, 3);
    CHECK(!m.pack[2].soc_valid);
    CHECK_EQ(m.pack[0].last_seen_ms, 0);
    CHECK(!m.pack[0].cycles_valid);
    CHECK(!m.pack[0].temps_valid);
}

static void test_bms_line(void)
{
    system_model_t m, d;
    warning_set_t w;
    uint32_t seq = 0;

    read_fixture("normal.json");
    CHECK(bms_decode_snapshot(g_file, &m, NULL));
    m.pack[1].cell_mv[5] = 3333;
    warnings_evaluate(&m, &w);

    const size_t n = bms_link_encode(&m, &w, &g_meta, 77, g_out, sizeof g_out);
    CHECK(n > 0);
    CHECK_EQ(g_out[n - 1], '\n');
    CHECK(strncmp(g_out, "{\"t\":\"bms\",\"seq\":77,\"s\":{", 24) == 0);
    CHECK(bms_decode_line(g_out, &d, &seq));
    CHECK_EQ(seq, 77);
    CHECK_EQ(d.pack[1].cell_mv[5], 3333);
}

static void test_bms_worst_case_fits(void)
{
    static system_model_t m;
    static warning_set_t w;
    static char line[LINK_LINE_MAX + 64];
    static char asm_buf[LINK_LINE_MAX];

    bms_model_init(&m);
    for (unsigned i = 0; i < BMS_PACK_COUNT; i++) {
        bms_pack_t *p = &m.pack[i];
        p->online = true;
        p->soc_valid = p->cycles_valid = p->cells_valid = p->temps_valid = true;
        p->temp_minmax_valid = true;
        p->pack_mv = -83200; p->pack_ma = -123456; p->soc_pct_x10 = 1000;
        p->charge_state = 2;
        p->cycles = 65535; p->remaining_mah = 4000000000u;
        p->cell_min_mv = 3000; p->cell_max_mv = 3600;
        p->cell_count = BMS_MAX_CELLS; p->temp_count = BMS_MAX_TEMPS;
        for (unsigned c = 0; c < BMS_MAX_CELLS; c++) p->cell_mv[c] = 3456;
        for (unsigned t = 0; t < BMS_MAX_TEMPS; t++) p->temp_c[t] = -12;
        p->balance_bits = ~(uint64_t)0;
        memset(p->alarms, 0xFF, sizeof p->alarms);
        p->alarm_active = true;
    }
    w.count = WARN_MAX;
    w.truncated = true;
    for (unsigned i = 0; i < WARN_MAX; i++) {
        w.item[i].code = WARN_BMS_FAULT;
        w.item[i].level = WARN_LEVEL_ALARM;
        w.item[i].pack = 3;
        w.item[i].a = w.item[i].b = 123456;
    }

    const size_t n = bms_link_encode(&m, &w, &g_meta, 4000000000u, line,
                                     sizeof line);
    CHECK(n > 0);
    CHECK(n <= LINK_LINE_MAX);
    CHECK(strstr(line, "\"faults_dropped\":32") != NULL);
    printf("  worst-case line: %lu bytes\n", (unsigned long)n);

    link_line_t l;
    link_line_init(&l, asm_buf, sizeof asm_buf);
    const char *got = NULL;
    size_t off = 0;
    unsigned lines = 0;
    while (off < n) {
        size_t chunk = n - off < 100 ? n - off : 100;
        const uint8_t *p = (const uint8_t *)line + off;
        size_t used = 0;
        while (used < chunk) {
            size_t u = 0;
            const char *r = link_line_feed(&l, p + used, chunk - used, &u);
            used += u;
            if (r) { got = r; lines++; }
        }
        off += chunk;
    }
    CHECK_EQ(lines, 1);
    CHECK(got != NULL);
    CHECK(got && strlen(got) == n - 1);
    CHECK(got && strncmp(got, line, n - 1) == 0);
    CHECK_EQ(l.dropped, 0);
    system_model_t d;
    CHECK(got && bms_decode_line(got, &d, NULL));
}

static void test_decode_rejects(void)
{
    system_model_t m, before;
    uint32_t up = 99;

    bms_model_init(&m);
    m.pack[0].pack_mv = 12345;
    before = m;

    const size_t n = read_fixture("normal.json");
    CHECK(n > 100);
    char cut[SNAPSHOT_JSON_MAX + 1];
    memcpy(cut, g_file, n / 2);
    cut[n / 2] = '\0';
    CHECK(!bms_decode_snapshot(cut, &m, &up));
    CHECK(memcmp(&m, &before, sizeof m) == 0);
    CHECK_EQ(up, 99);

    char *s = strstr(g_file, "\"schema\":1");
    CHECK(s != NULL);
    if (s) {
        s[9] = '2';
        CHECK(!bms_decode_snapshot(g_file, &m, &up));
        CHECK(memcmp(&m, &before, sizeof m) == 0);
    }

    CHECK(!bms_decode_line("{\"t\":\"cool\",\"seq\":1,\"s\":{}}", &m, NULL));
    CHECK(!bms_decode_line("{\"t\":\"bms\",\"seq\":1}", &m, NULL));
    CHECK(memcmp(&m, &before, sizeof m) == 0);
}

/* Replace the first `from` in the normal fixture with `to`; decode must fail
 * and leave m alone. */
static void rejects_mutation(const char *from, const char *to)
{
    system_model_t m, before;
    static char buf[SNAPSHOT_JSON_MAX + 64];

    bms_model_init(&m);
    m.pack[0].pack_mv = 12345;
    before = m;
    read_fixture("normal.json");
    char *at = strstr(g_file, from);
    CHECK(at != NULL);
    if (!at) return;
    snprintf(buf, sizeof buf, "%.*s%s%s", (int)(at - g_file), g_file, to,
             at + strlen(from));
    CHECK(!bms_decode_snapshot(buf, &m, NULL));
    CHECK(memcmp(&m, &before, sizeof m) == 0);
}

static void test_decode_rejects_more(void)
{
    static const char c24[] =
        "3466,3467,3468,3469,3465,3466,3467,3468,3469,3465,3466,3467,3468,3469,"
        "3465,3466,3467,3468,3469,3465,3466,3467,3468,3469";
    rejects_mutation("\"mv\":83200", "\"mv\":\"x\"");
    /* 49 cells: replace pack 1's 24 cells with 49 */
    rejects_mutation(c24, "3466,3467,3468,3469,3465,3466,3467,3468,3469,3465,3466,3467,3468,"
        "3469,3465,3466,3467,3468,3469,3465,3466,3467,3468,3469,3465,3466,3467,3468,3469,3465,"
        "3466,3467,3468,3469,3465,3466,3467,3468,3469,3465,3466,3467,3468,3469,3465,3466,3467,"
        "3468,3469");
    rejects_mutation("3466,3467", "3466.5,3467");
    rejects_mutation("\"cells_mv\":[3466", "\"cells_mv\":[\"3466\"");
    rejects_mutation("\"mv\":83200", "\"mv\":1e999");
    rejects_mutation("\"mv\":83200", "\"mv\":99999999999999999999");
    rejects_mutation("\"remaining_mah\":152000", "\"remaining_mah\":-1");
    rejects_mutation("\"balancing\":[]", "\"balancing\":[1.5]");
    rejects_mutation("\"balancing\":[]", "\"balancing\":[\"1\"]");
    rejects_mutation("\"temps_c\":[18,19]", "\"temps_c\":[18,true]");
    /* pack count != 3: drop the last pack */
    {
        system_model_t m;
        static char buf[SNAPSHOT_JSON_MAX];
        read_fixture("normal.json");
        char *two = strstr(g_file, ",{\"addr\":3");
        char *end = strstr(g_file, "],\"warnings\"");
        CHECK(two && end);
        if (two && end) {
            snprintf(buf, sizeof buf, "%.*s%s", (int)(two - g_file), g_file, end);
            CHECK(!bms_decode_snapshot(buf, &m, NULL));
        }
    }
    /* trailing garbage, but trailing whitespace is accepted */
    {
        system_model_t m;
        static char buf[SNAPSHOT_JSON_MAX + 64];
        read_fixture("normal.json");
        snprintf(buf, sizeof buf, "%s x", g_file);
        CHECK(!bms_decode_snapshot(buf, &m, NULL));
        snprintf(buf, sizeof buf, "%s}", g_file);
        CHECK(!bms_decode_snapshot(buf, &m, NULL));
        snprintf(buf, sizeof buf, "%s\r\n", g_file);
        CHECK(bms_decode_snapshot(buf, &m, NULL));
        CHECK(!bms_decode_line("{\"t\":\"bms\",\"seq\":1,\"s\":{}}x", &m, NULL));
    }
}

int main(void)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "roundtrip normal",      test_fixture_roundtrip_normal },
        { "roundtrip offline",     test_fixture_roundtrip_offline },
        { "roundtrip weak-cell",   test_fixture_roundtrip_weak_cell },
        { "roundtrip all-offline", test_fixture_roundtrip_all_offline },
        { "offline pack bare",     test_offline_pack_bare },
        { "bms line",              test_bms_line },
        { "worst case fits",       test_bms_worst_case_fits },
        { "decode rejects more",   test_decode_rejects_more },
        { "decode rejects",        test_decode_rejects },
    };
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        const int before = g_fail;
        tests[i].fn();
        printf("%-24s %s\n", tests[i].name, g_fail == before ? "ok" : "FAILED");
    }
    printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
