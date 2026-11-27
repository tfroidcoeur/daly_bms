#define _GNU_SOURCE   /* posix_openpt */
/* Host unit tests for lib/link: the line assembler. */
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "link_json.h"
#include "link_line.h"
#include "link_proto.h"
#include "link_tty.h"
#include "link_tx.h"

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
    CHECK(strcmp(out, "a b") == 0);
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

/* Write a line with every kind of field into a cap-byte buffer. */
static size_t write_all(char *buf, size_t cap, int *ok)
{
    lj_writer_t w;
    lj_begin(&w, buf, cap, "cmd");
    lj_int(&w, "id", -123456);
    lj_str(&w, "line", "a\"b\\c\nd");
    lj_raw(&w, "s", "{\"seq\":5}");
    const size_t n = lj_end(&w);
    *ok = w.ok;
    return n;
}

static void test_lj_overflow_everywhere(void)
{
    char full[128], buf[128];
    int ok;
    const size_t len = write_all(full, sizeof full, &ok);
    CHECK(ok && len > 0);
    /* Every capacity short of len + 1 overflows at a different place. */
    for (size_t cap = 1; cap <= len; cap++) {
        memset(buf, 'x', sizeof buf);
        CHECK_EQ(write_all(buf, cap, &ok), 0);
        CHECK(!ok);
        CHECK(memchr(buf, '\0', cap) != NULL); /* still terminated in cap */
    }
    memset(buf, 'x', sizeof buf);
    CHECK_EQ(write_all(buf, len + 1, &ok), len);
    CHECK(strcmp(buf, full) == 0);
    CHECK_EQ(write_all(buf, 0, &ok), 0);
}

static void test_lj_get_str_odd_escapes(void)
{
    char out[16];
    /* Must return safely; the result may be either. */
    (void)lj_get_str("{\"t\":\"\\u12\"}", "t", out, sizeof out);
    (void)lj_get_str("{\"t\":\"\\u\"}", "t", out, sizeof out);
    (void)lj_get_str("{\"t\":\"\\u12", "t", out, sizeof out);
    (void)lj_get_str("{\"t\":\"\\", "t", out, sizeof out);
    (void)lj_get_str("{\"t\":\"\\u12zz\"}", "t", out, sizeof out);
    CHECK(lj_get_str("{\"t\":\"a\\u0041b\"}", "t", out, sizeof out));
    CHECK(strcmp(out, "a?b") == 0);
    CHECK(lj_get_str("{\"t\":\"\\u12\"}", "t", out, sizeof out));
    CHECK(strcmp(out, "?") == 0);
    CHECK(!lj_get_str("{\"t\":\"\\u12", "t", out, sizeof out));
}

static void test_lj_escapes_read(void)
{
    char out[16];
    CHECK(lj_get_str("{\"a\":\"x\\\\y\\tz\\/\"}", "a", out, sizeof out));
    CHECK(strcmp(out, "x\\y\tz/") == 0);
}

static void test_lj_int_limits(void)
{
    char buf[96];
    lj_writer_t w;
    long long v = 0;
    lj_begin(&w, buf, sizeof buf, "x");
    lj_int(&w, "max", LLONG_MAX);
    lj_int(&w, "min", LLONG_MIN);
    CHECK(lj_end(&w) > 0);
    CHECK(lj_get_int(buf, "max", &v) && v == LLONG_MAX);
    CHECK(lj_get_int(buf, "min", &v) && v == LLONG_MIN);
    CHECK(!lj_get_int("{\"a\":9223372036854775808}", "a", &v));
    CHECK(!lj_get_int("{\"a\":-9223372036854775809}", "a", &v));
    CHECK(!lj_get_int("{\"a\":99999999999999999999}", "a", &v));
}

/* A real tty may come with 2 stop bits, flow control, echo: all must end up off. */
static void test_tty_raw_8n1(void)
{
    const int m = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(m >= 0);
    if (m < 0) return;
    char *slave = (grantpt(m) == 0 && unlockpt(m) == 0) ? ptsname(m) : NULL;
    CHECK(slave != NULL);
    if (slave) {
        const int s = open(slave, O_RDWR | O_NOCTTY);
        struct termios t;
        CHECK(s >= 0 && tcgetattr(s, &t) == 0);
        t.c_cflag |= CSTOPB | PARENB | CRTSCTS;
        t.c_lflag |= ECHO | ICANON;
        CHECK(tcsetattr(s, TCSANOW, &t) == 0);
        close(s);

        const int fd = link_tty_open(slave);
        CHECK(fd >= 0);
        if (fd >= 0) {
            CHECK(tcgetattr(fd, &t) == 0);
            CHECK((t.c_cflag & CSIZE) == CS8);
            CHECK(!(t.c_cflag & (CSTOPB | PARENB | CRTSCTS)));
            CHECK((t.c_cflag & (CLOCAL | CREAD)) == (CLOCAL | CREAD));
            CHECK(!(t.c_lflag & (ECHO | ICANON | ISIG)));
            CHECK(!(t.c_iflag & (IXON | IXOFF | ICRNL)));
            CHECK(!(t.c_oflag & OPOST));
            CHECK(t.c_cc[VMIN] == 0 && t.c_cc[VTIME] == 0);
            CHECK(cfgetispeed(&t) == B115200 && cfgetospeed(&t) == B115200);
            close(fd);
        }
    }
    close(m);
}

static void test_pty_line(void)
{
    char path[256];
    const char *dir = getenv("XDG_RUNTIME_DIR");
    snprintf(path, sizeof path, "%s/lier-test-pty-%d", dir ? dir : ".", (int)getpid());

    const int m = link_pty_create(path);
    CHECK(m >= 0);
    const int t = link_tty_open(path);
    CHECK(t >= 0);
    if (m >= 0 && t >= 0) {
        const char msg[] = "{\"t\":\"hb\",\"seq\":1}\n";
        CHECK(write(m, msg, sizeof msg - 1) == (ssize_t)(sizeof msg - 1));

        link_line_t l;
        char buf[128];
        link_line_init(&l, buf, sizeof buf);
        const char *line = NULL;
        for (int i = 0; i < 100 && !line; i++) {
            uint8_t b[64];
            const ssize_t n = read(t, b, sizeof b);
            if (n > 0) {
                size_t used = 0;
                line = link_line_feed(&l, b, (size_t)n, &used);
            } else {
                usleep(10000);
            }
        }
        CHECK(line && strcmp(line, "{\"t\":\"hb\",\"seq\":1}") == 0);
    }
    if (t >= 0) close(t);
    if (m >= 0) close(m);
    unlink(path);
}

/* Mock writer: g_accept is the byte budget left, spent across calls; negative means error. */
static char g_wire[2 * LINK_LINE_MAX];
static size_t g_wire_len;
static int g_accept;

static int mock_write(void *user, const char *buf, size_t len)
{
    (void)user;
    if (g_accept < 0) {
        return -1;
    }
    size_t n = len < (size_t)g_accept ? len : (size_t)g_accept;
    memcpy(g_wire + g_wire_len, buf, n);
    g_wire_len += n;
    g_accept -= (int)n;
    return (int)n;
}

static void tx_reset(link_tx_t *t, int accept)
{
    g_wire_len = 0;
    g_accept = accept;
    link_tx_init(t, mock_write, NULL);
}

static link_tx_t g_tx;

static void test_tx_partial(void)
{
    tx_reset(&g_tx, 4);
    const char line[] = "{\"t\":\"hb\",\"seq\":12345}\n";
    const size_t n = sizeof line - 1;
    CHECK(link_tx_send(&g_tx, line, n));
    CHECK(g_wire_len == 4);
    for (int i = 0; i < 20; i++) {
        g_accept = 4;
        link_tx_poll(&g_tx);
    }
    CHECK(g_wire_len == n && memcmp(g_wire, line, n) == 0);
    CHECK(g_tx.dropped == 0);
}

static void test_tx_pending_drops_whole(void)
{
    tx_reset(&g_tx, 3);
    const char a[] = "{\"a\":1}\n", b[] = "{\"b\":2}\n";
    CHECK(link_tx_send(&g_tx, a, sizeof a - 1));
    g_accept = 3;
    CHECK(!link_tx_send(&g_tx, b, sizeof b - 1));   /* poll accepts 3 more only */
    CHECK(g_tx.dropped == 1);
    g_accept = 100;
    link_tx_poll(&g_tx);
    CHECK(g_wire_len == sizeof a - 1 && memcmp(g_wire, a, sizeof a - 1) == 0);
    CHECK(link_tx_send(&g_tx, b, sizeof b - 1));    /* aligned again */
    CHECK(g_wire_len == sizeof a + sizeof b - 2);
    CHECK(memcmp(g_wire + sizeof a - 1, b, sizeof b - 1) == 0);
}

static void test_tx_error_discards(void)
{
    tx_reset(&g_tx, 3);
    const char a[] = "{\"a\":1}\n";
    CHECK(link_tx_send(&g_tx, a, sizeof a - 1));    /* tail pending */
    g_accept = -1;
    link_tx_poll(&g_tx);                            /* error: tail discarded */
    g_accept = 100;
    const size_t before = g_wire_len;
    link_tx_poll(&g_tx);
    CHECK(g_wire_len == before);                    /* nothing left to flush */
    g_accept = -1;
    CHECK(!link_tx_send(&g_tx, a, sizeof a - 1));   /* error drops the line */
    g_accept = 100;
    CHECK(link_tx_send(&g_tx, a, sizeof a - 1));
    CHECK(g_wire_len == before + 1 + sizeof a - 1   /* resync "\n" first */);
}

static void test_tx_resync(void)
{
    tx_reset(&g_tx, 3);
    const char a[] = "{\"a\":1}\n", b[] = "{\"b\":2}\n";
    CHECK(link_tx_send(&g_tx, a, sizeof a - 1));    /* 3 bytes out, tail pending */
    g_accept = -1;
    link_tx_poll(&g_tx);                            /* error cuts the line */
    g_accept = 100;
    CHECK(link_tx_send(&g_tx, b, sizeof b - 1));
    CHECK(g_wire_len == 3 + 1 + sizeof b - 1);
    CHECK(memcmp(g_wire, a, 3) == 0 && g_wire[3] == '\n');
    CHECK(memcmp(g_wire + 4, b, sizeof b - 1) == 0);
    CHECK(link_tx_send(&g_tx, b, sizeof b - 1));    /* only once */
    CHECK(g_wire_len == 4 + 2 * (sizeof b - 1));
}

static void test_tx_oversize(void)
{
    static char big[LINK_LINE_MAX + 1];
    memset(big, 'x', sizeof big);
    big[sizeof big - 1] = '\n';
    tx_reset(&g_tx, 100);
    CHECK(!link_tx_send(&g_tx, big, sizeof big));
    CHECK(g_wire_len == 0 && g_tx.dropped == 1);
}

static void test_pty_create_paths(void)
{
    char link[300], other[300];
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(link, sizeof link, "%s/lier-test-link-%d", rt ? rt : ".", (int)getpid());
    snprintf(other, sizeof other, "%s/lier-test-file-%d", rt ? rt : ".", (int)getpid());

    /* A stale symlink is replaced. */
    CHECK(symlink("/nonexistent", link) == 0);
    const int m = link_pty_create(link);
    CHECK(m >= 0);
    char target[256];
    const ssize_t n = readlink(link, target, sizeof target - 1);
    CHECK(n > 0);
    if (n > 0) {
        target[n] = '\0';
        CHECK(strcmp(target, "/nonexistent") != 0);
    }
    if (m >= 0) close(m);
    unlink(link);

    /* A regular file is refused and left alone. */
    FILE *f = fopen(other, "w");
    CHECK(f != NULL);
    if (f) {
        fputs("keep", f);
        fclose(f);
        CHECK(link_pty_create(other) == -1);
        char back[8] = "";
        f = fopen(other, "r");
        CHECK(f && fgets(back, sizeof back, f) && strcmp(back, "keep") == 0);
        if (f) fclose(f);
    }
    unlink(other);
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
        { "lj overflow all", test_lj_overflow_everywhere },
        { "lj odd escapes", test_lj_get_str_odd_escapes },
        { "lj escapes",    test_lj_escapes_read },
        { "lj int limits", test_lj_int_limits },
        { "tty raw 8N1",   test_tty_raw_8n1 },
        { "pty line",      test_pty_line },
        { "tx partial",    test_tx_partial },
        { "tx pending",    test_tx_pending_drops_whole },
        { "tx error",      test_tx_error_discards },
        { "tx resync",     test_tx_resync },
        { "tx oversize",   test_tx_oversize },
        { "pty paths",     test_pty_create_paths },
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
