/*
 * Headless cooling node: the cooler core on a real CAN socket plus the serial
 * link on a pty, no display.
 *
 *     sim_cooler_node <ifname> --link <path> [--side L|R] [--cob-id 0x282]
 *
 * stdin is the console, as in sim_cooler. Every 250 ms a `cool` line is
 * written to the link; `hello` and `cfg` go out when due and after any cfg
 * change. Lines from the link go to link_node_on_line. Nothing here waits for
 * the other end of the pty; a line is never cut (link_tx).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "can_socketcan.h"
#include "esp32kit/cmd.h"
#include "cooler.h"
#include "cooler_cmd.h"
#include "cooler_link.h"
#include "link_line.h"
#include "link_node.h"
#include "link_proto.h"
#include "link_tty.h"
#include "link_tx.h"
#include "sevcon_tpdo.h"

static volatile sig_atomic_t g_stop;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static cooler_cfg_t    g_cfg;
static cooler_t        g_cooler;
static cooler_status_t g_st;
static can_link_t      g_can;
static link_tx_t       g_tx;            /* ~8 KB */
static link_node_t     g_node;          /* ~4.8 KB: never on the stack */
static int             g_link_fd = -1;
static bool            g_cfg_dirty = true;   /* send cfg right after the first hello */

static void con_print(void *user, const char *s)
{
    (void)user;
    puts(s);
    fflush(stdout);
}

static uint32_t con_now(void *user)
{
    (void)user;
    return host_millis();
}

/* Called after every applied cfg change, from the console or the link. */
static bool on_persist(const cooler_cfg_t *cfg, void *user)
{
    (void)cfg; (void)user;
    g_cfg_dirty = true;
    return true;
}

static cooler_cmd_ctx_t g_cmd_ctx = {
    .cfg = &g_cfg, .cooler = &g_cooler,
    .print = con_print, .persist = on_persist, .now_ms = con_now, .user = NULL,
};
static const cmd_t *g_cmds;
static size_t       g_ncmds;

static int tty_write(void *user, const char *buf, size_t n)
{
    (void)user;
    if (g_link_fd < 0) {
        return -1;
    }
    const ssize_t r = write(g_link_fd, buf, n);
    if (r >= 0) {
        return (int)r;
    }
    return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
}

/* link_node's writer: fire-and-forget through the line-atomic sender. */
static void link_write(void *user, const char *buf, size_t n)
{
    (void)user;
    (void)link_tx_send(&g_tx, buf, n);
}

static bool g_stdin_open = true;
static char g_line[256];
static size_t g_line_len;
static bool g_line_overflow;

static void console_poll(void)
{
    char c;

    while (g_stdin_open) {
        const ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 0) {
            g_stdin_open = false;
        } else if (n < 0) {
            if (errno != EAGAIN && errno != EINTR) {
                g_stdin_open = false;
            }
            return;
        } else if (c == '\n') {
            g_line[g_line_len] = '\0';
            g_line_len = 0;
            if (g_line_overflow) {
                g_line_overflow = false;
                printf("error: line too long (max %zu chars), ignored\n", sizeof g_line - 1);
            } else {
                cmd_dispatch(g_cmds, g_ncmds, g_line);
            }
            fflush(stdout);
        } else if (c != '\r') {
            if (g_line_len < sizeof g_line - 1) {
                g_line[g_line_len++] = c;
            } else {
                g_line_overflow = true;
            }
        }
    }
}

static void link_poll(uint32_t now)
{
    static char buf[LINK_LINE_MAX + 1];
    static link_line_t ll;
    static bool init;
    uint8_t rx[256];

    if (!init) {
        link_line_init(&ll, buf, sizeof buf);
        init = true;
    }
    for (;;) {
        const ssize_t n = read(g_link_fd, rx, sizeof rx);
        if (n <= 0) {
            return;
        }
        size_t off = 0;
        while (off < (size_t)n) {
            size_t used = 0;
            const char *line = link_line_feed(&ll, rx + off, (size_t)n - off, &used);
            off += used;
            if (line) {
                /* Route the console output of this command into the rep. */
                g_cmd_ctx.print = link_node_print;
                g_cmd_ctx.user = &g_node;
                link_node_on_line(&g_node, line, now);
                g_cmd_ctx.print = con_print;
                g_cmd_ctx.user = NULL;
            }
        }
    }
}

static int g_stdin_fl = -1;

static void restore_stdin(void)
{
    if (g_stdin_fl >= 0) {
        fcntl(STDIN_FILENO, F_SETFL, g_stdin_fl);
    }
}

int main(int argc, char **argv)
{
    const char *ifname = NULL, *link_path = NULL, *side = "L";
    long cob_id = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--link") == 0 && i + 1 < argc) {
            link_path = argv[++i];
        } else if (strcmp(argv[i], "--side") == 0 && i + 1 < argc) {
            side = argv[++i];
        } else if (strcmp(argv[i], "--cob-id") == 0 && i + 1 < argc) {
            cob_id = strtol(argv[++i], NULL, 0);
        } else if (argv[i][0] != '-' && !ifname) {
            ifname = argv[i];
        } else {
            ifname = NULL;
            break;
        }
    }
    if (!ifname || !link_path || (strcmp(side, "L") != 0 && strcmp(side, "R") != 0)) {
        fprintf(stderr, "usage: %s <ifname> --link <path> [--side L|R] [--cob-id 0x282]\n",
                argv[0]);
        return 2;
    }

    g_link_fd = link_pty_create(link_path);
    if (g_link_fd < 0) {
        fprintf(stderr, "cannot create pty at %s\n", link_path);
        return 1;
    }
    if (!can_socketcan_open(&g_can, ifname, NULL)) {
        return 1;
    }
    signal(SIGINT, on_sigint);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);

    g_stdin_fl = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (g_stdin_fl >= 0) {
        atexit(restore_stdin);
        fcntl(STDIN_FILENO, F_SETFL, g_stdin_fl | O_NONBLOCK);
    }

    cooler_cfg_defaults(&g_cfg);
    if (cob_id >= 0) {
        g_cfg.cob_id = (uint32_t)cob_id;
    }
    const uint32_t t0 = host_millis();
    cooler_init(&g_cooler, &g_cfg, t0);
    g_cmds = cooler_cmd_bind(&g_cmd_ctx, &g_ncmds);

    g_node.cmds = g_cmds;
    g_node.ncmds = g_ncmds;
    g_node.node = "cool";
    g_node.side = side;
    g_node.fw = "sim";
    g_node.write = link_write;
    g_node.user = NULL;
    link_tx_init(&g_tx, tty_write, NULL);
    link_node_init(&g_node, t0);

    printf("sim_cooler_node: %s, link %s, side %s; console on stdin\n", ifname, link_path, side);

    uint32_t seq = 0, last_cool = t0;
    char out[1024];

    while (!g_stop) {
        const uint32_t now = host_millis();

        const sevcon_tpdo_cfg_t tcfg = {
            .cob_id          = g_cfg.cob_id,
            .temp_offset     = g_cfg.temp_offset,
            .heatsink_offset = g_cfg.heatsink_offset,
        };
        can_frame_t f;
        while (can_link_recv(&g_can, &f)) {
            sevcon_sample_t s;
            if (sevcon_tpdo_decode(&f, &tcfg, &s)) {
                cooler_on_sample(&g_cooler, &s, now);
            }
        }

        console_poll();
        link_tx_poll(&g_tx);
        link_poll(now);

        cooler_tick(&g_cooler, now);
        cooler_get_status(&g_cooler, now, &g_st);

        if (link_node_hello_due(&g_node, now)) {
            g_cfg_dirty = true;
        }
        if (g_cfg_dirty) {
            const size_t n = cooler_link_encode_cfg(&g_cfg, out, sizeof out);
            if (n && link_tx_send(&g_tx, out, n)) {
                g_cfg_dirty = false;
            }
        }
        if ((uint32_t)(now - last_cool) >= LINK_COOL_PERIOD_MS) {
            last_cool = now;
            const size_t n = cooler_link_encode_status(&g_st, seq++, out, sizeof out);
            if (n) {
                (void)link_tx_send(&g_tx, out, n);
            }
        }
        sleep_ms(5);
    }

    can_socketcan_close(&g_can);
    close(g_link_fd);
    unlink(link_path);
    return 0;
}
