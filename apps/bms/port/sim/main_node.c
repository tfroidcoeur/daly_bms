/*
 * Headless BMS node: the Daly poller and model on a real CAN socket, plus the
 * serial link on a pty.
 *
 *     sim_bms_node <ifname> --link <path>
 *
 * Every 1000 ms a `bms` line (live snapshot, req NULL) is written to the link,
 * after a `hello` when due. Lines from the link go to link_node_on_line. The
 * node never waits for the other end of the pty.
 */
#include <signal.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bms_link.h"
#include "bms_model.h"
#include "daly_proto.h"
#include "link_line.h"
#include "link_node.h"
#include "link_proto.h"
#include "link_tty.h"
#include "link_tx.h"
#include "poller.h"
#include "sim_can.h"
#include "warnings.h"

static volatile sig_atomic_t g_stop;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static link_tx_t   g_tx;                   /* ~8 KB */
static link_node_t g_node;                 /* ~4.8 KB: never on the stack */
static int         g_link_fd = -1;
static char        g_out[LINK_LINE_MAX + 1];   /* the bms line is ~8 KB */
static char        g_inbuf[LINK_LINE_MAX + 1];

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

static void link_poll(link_line_t *ll, uint32_t now)
{
    uint8_t rx[256];

    for (;;) {
        const ssize_t n = read(g_link_fd, rx, sizeof rx);
        if (n <= 0) {
            return;
        }
        size_t off = 0;
        while (off < (size_t)n) {
            size_t used = 0;
            const char *line = link_line_feed(ll, rx + off, (size_t)n - off, &used);
            off += used;
            if (line) {
                link_node_on_line(&g_node, line, now);
            }
        }
    }
}

int main(int argc, char **argv)
{
    const char *ifname = NULL, *link_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--link") == 0 && i + 1 < argc) {
            link_path = argv[++i];
        } else if (argv[i][0] != '-' && !ifname) {
            ifname = argv[i];
        } else {
            ifname = NULL;
            break;
        }
    }
    if (!ifname || !link_path) {
        fprintf(stderr, "usage: %s <ifname> --link <path>\n", argv[0]);
        return 2;
    }

    g_link_fd = link_pty_create(link_path);
    if (g_link_fd < 0) {
        fprintf(stderr, "cannot create pty at %s\n", link_path);
        return 1;
    }
    can_link_t can;
    if (!can_socketcan_open(&can, ifname, &BMS_DALY_FILTER)) {
        return 1;
    }
    signal(SIGINT, on_sigint);
    signal(SIGPIPE, SIG_IGN);

    static system_model_t model;
    poller_t poller;
    bms_model_init(&model);
    poller_init(&poller, &model, poller_default_cfg());

    const uint32_t t0 = host_millis();
    g_node.cmds = NULL;
    g_node.ncmds = 0;
    g_node.node = "bms";
    g_node.side = "";
    g_node.fw = "sim";
    g_node.write = link_write;
    g_node.user = NULL;
    link_tx_init(&g_tx, tty_write, NULL);
    link_node_init(&g_node, t0);

    link_line_t ll;
    link_line_init(&ll, g_inbuf, sizeof g_inbuf);

    printf("sim_bms_node: %s, link %s\n", ifname, link_path);
    fflush(stdout);

    uint32_t seq = 0, last_bms = t0;

    while (!g_stop) {
        const uint32_t now = host_millis();

        can_frame_out_t tx;
        if (poller_tick(&poller, now, &tx)) {
            (void)bms_can_send(&can, &tx);
        }
        uint32_t id;
        uint8_t data[8], len;
        while (bms_can_recv_ext(&can, &id, data, &len)) {
            poller_on_frame(&poller, id, data, len, now);
        }

        link_tx_poll(&g_tx);
        link_poll(&ll, now);
        (void)link_node_hello_due(&g_node, now);

        if ((uint32_t)(now - last_bms) >= LINK_BMS_PERIOD_MS) {
            last_bms = now;
            static warning_set_t warn;
            warnings_evaluate(&model, &warn);
            const snapshot_meta_t meta = { .req = NULL, .fw = "sim", .uptime_s = now / 1000 };
            const size_t n = bms_link_encode(&model, &warn, &meta, seq++, g_out, sizeof g_out);
            if (n) {
                (void)link_tx_send(&g_tx, g_out, n);
            }
        }
        sleep_ms(2);
    }

    can_socketcan_close(&can);
    close(g_link_fd);
    unlink(link_path);
    return 0;
}
