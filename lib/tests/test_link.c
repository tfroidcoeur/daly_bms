/* Host unit tests for lib/link: the line assembler. */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "link_json.h"
#include "link_line.h"
#include "link_proto.h"

int g_fail, g_checks;

static char g_buf[LINK_LINE_MAX + 1];

/* Feed a whole string; collect up to max lines into out (copied). */
static int feed_all(link_line_t *l, const char *s, size_t n, char out[][64],
                    int max)
{
    int count = 0;
    size_t off = 0;
    while (off < n) {
        size_t used = 0;
        const char *line = link_line_feed(l, (const uint8_t *)s + off, n - off,
                                          &used);
        off += used;
        if (line && count < max) {
            strncpy(out[count], line, 63);
            out[count][63] = '\0';
            count++;
        }
    }
    return count;
}

static void test_line_basic(void)
{
    link_line_t l;
    char out[4][64];
    link_line_init(&l, g_buf, sizeof g_buf);
    int n = feed_all(&l, "a\nb\r\n", 5, out, 4);
    CHECK_EQ(n, 2);
    CHECK(strcmp(out[0], "a") == 0);
    CHECK(strcmp(out[1], "b") == 0);
}

static void test_line_split(void)
{
    link_line_t l;
    char out[4][64];
    link_line_init(&l, g_buf, sizeof g_buf);
    const char *a = "{\"t\":", *b = "\"hb\"}\n";
    CHECK_EQ(feed_all(&l, a, strlen(a), out, 4), 0);
    CHECK_EQ(feed_all(&l, b, strlen(b), out, 4), 1);
    CHECK(strcmp(out[0], "{\"t\":\"hb\"}") == 0);
}

static void test_line_overflow(void)
{
    link_line_t l;
    char out[4][64];
    static char big[LINK_LINE_MAX + 11];
    link_line_init(&l, g_buf, sizeof g_buf);
    memset(big, 'x', LINK_LINE_MAX + 10);
    big[LINK_LINE_MAX + 10] = '\n';
    CHECK_EQ(feed_all(&l, big, sizeof big, out, 4), 0);
    CHECK_EQ(l.dropped, 1);
    CHECK_EQ(feed_all(&l, "ok\n", 3, out, 4), 1);
    CHECK(strcmp(out[0], "ok") == 0);
}

static void test_line_resync(void)
{
    link_line_t l;
    char out[4][64];
    link_line_init(&l, g_buf, sizeof g_buf);
    feed_all(&l, "{\"t\":\"h", 7, out, 4);
    link_line_reset(&l);
    const char *s = "lf\"}\n{\"t\":\"hb\"}\n";
    CHECK_EQ(feed_all(&l, s, strlen(s), out, 4), 2);
    CHECK(strcmp(out[0], "lf\"}") == 0);
    CHECK(strcmp(out[1], "{\"t\":\"hb\"}") == 0);
}

static void test_line_empty(void)
{
    link_line_t l;
    char out[4][64];
    link_line_init(&l, g_buf, sizeof g_buf);
    CHECK_EQ(feed_all(&l, "\n", 1, out, 4), 0);
}

static void test_lj_roundtrip(void)
{
    char buf[128], out[32];
    lj_writer_t w;
    long long id = 0;
    lj_begin(&w, buf, sizeof buf, "cmd");
    lj_int(&w, "id", 7);
    lj_str(&w, "line", "out \"x\"\n");
    size_t n = lj_end(&w);
    CHECK(n > 0 && n == strlen(buf));
    CHECK(buf[n - 1] == '\n');
    CHECK(lj_type_is(buf, "cmd"));
    CHECK(lj_get_int(buf, "id", &id) && id == 7);
    CHECK(lj_get_str(buf, "line", out, sizeof out));
    CHECK(strcmp(out, "out \"x\"\n") == 0);
    CHECK(!lj_get_str(buf, "id", out, sizeof out));
    CHECK(!lj_get_int(buf, "line", &id));
    CHECK(!lj_get_str(buf, "line", out, 4)); /* does not fit */
}

static void test_lj_raw_and_control(void)
{
    char buf[128], out[16];
    lj_writer_t w;
    lj_begin(&w, buf, sizeof buf, "bms");
    lj_raw(&w, "s", "{\"seq\":5}");
    lj_str(&w, "c", "a\tb");
    CHECK(lj_end(&w) > 0);
    CHECK(strcmp(buf, "{\"t\":\"bms\",\"s\":{\"seq\":5},\"c\":\"a b\"}\n") == 0);
    CHECK(lj_get_str(buf, "c", out, sizeof out));
}

static void test_lj_overflow(void)
{
    char buf[10];
    lj_writer_t w;
    lj_begin(&w, buf, sizeof buf, "cmd");
    lj_int(&w, "id", 7);
    CHECK_EQ(lj_end(&w), 0);
    CHECK(!w.ok);
}

static void test_lj_nested_ignored(void)
{
    const char *line = "{\"t\":\"bms\",\"s\":{\"seq\":5},\"seq\":9}";
    long long v = 0;
    CHECK(lj_get_int(line, "seq", &v) && v == 9);
    const char *l2 = "{\"a\":[1,{\"seq\":3}],\"b\":\"}\\\"{[\",\"seq\":4}";
    CHECK(lj_get_int(l2, "seq", &v) && v == 4);
    CHECK(!lj_get_int("{\"s\":{\"seq\":5}}", "seq", &v));
}

static void test_lj_malformed(void)
{
    CHECK(!lj_type_is("{\"t\":\"hb\"", "hb"));
    CHECK(!lj_type_is("garbage", "hb"));
    CHECK(!lj_type_is("{\"t\":hb}", "hb"));
    CHECK(!lj_type_is("", "hb"));
    CHECK(lj_type_is("{\"t\":\"hb\"}\r", "hb"));
    CHECK(!lj_type_is("{\"t\":\"hb\"}", "bms"));
}

static void test_lj_negative(void)
{
    char buf[64];
    lj_writer_t w;
    long long v = 0;
    lj_begin(&w, buf, sizeof buf, "x");
    lj_int(&w, "age", -1);
    CHECK(lj_end(&w) > 0);
    CHECK(lj_get_int(buf, "age", &v) && v == -1);
}

int main(void)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "line basic",    test_line_basic },
        { "line split",    test_line_split },
        { "line overflow", test_line_overflow },
        { "line resync",   test_line_resync },
        { "line empty",    test_line_empty },
        { "lj roundtrip",  test_lj_roundtrip },
        { "lj raw",        test_lj_raw_and_control },
        { "lj overflow",   test_lj_overflow },
        { "lj nested",     test_lj_nested_ignored },
        { "lj malformed",  test_lj_malformed },
        { "lj negative",   test_lj_negative },
    };

    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        const int before = g_fail;
        tests[i].fn();
        printf("%-32s %s\n", tests[i].name,
               g_fail == before ? "ok" : "FAILED");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
