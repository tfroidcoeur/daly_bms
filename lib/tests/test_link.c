/* Host unit tests for lib/link: the line assembler. */
#include <stdio.h>
#include <string.h>

#include "check.h"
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

int main(void)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "line basic",    test_line_basic },
        { "line split",    test_line_split },
        { "line overflow", test_line_overflow },
        { "line resync",   test_line_resync },
        { "line empty",    test_line_empty },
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
