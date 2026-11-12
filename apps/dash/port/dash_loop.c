/*
 * Shared main loop of the dashboard ports (sim_dash, lier-dash): node links,
 * the stdin console, command/reply matching, the heartbeat, dash_tick and
 * dash_ui_update. Display and input setup stay with each port.
 *
 * stdin is only read after poll() says it is readable and is never made
 * non-blocking (it may be the shared tty). At EOF (stdin from /dev/null, as under
 * systemd) the console just turns itself off.
 */
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dash_loop.h"
#include "dash_ui.h"
#include "link_line.h"
#include "link_proto.h"
#include "link_tty.h"
#include "link_tx.h"

#define REOPEN_MS   1000u
#define MAX_PENDING 8

typedef struct {
    const char  *path;          /* NULL: this link stays down */
    int          fd;
    uint32_t     next_open_ms;
    link_line_t  line;
    char         buf[LINK_LINE_MAX + 1];
    link_tx_t    tx;
} dash_port_t;

typedef struct {
    bool     active;
    uint32_t id;
    dash_link_id_t link;
    uint32_t sent_ms;
} pending_t;

typedef struct {
    dash_state_t d;
    dash_port_t  port[DASH_LINK_COUNT];
    pending_t    pend[MAX_PENDING];
    uint32_t     next_hb_ms;
    uint32_t     seen_rep;
    char         con[256];
    size_t       con_len;
    bool         con_overflow, stdin_open;
} dash_app_t;

static dash_app_t g_app;

/* ---------------------------------------------------------------- links */

static int port_write(void *user, const char *buf, size_t n)
{
    dash_port_t *p = user;
    if (p->fd < 0) {
        return -1;
    }
    const ssize_t r = write(p->fd, buf, n);
    if (r >= 0) {
        return (int)r;
    }
    return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
}

static void port_close(dash_port_t *p, uint32_t now)
{
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
        printf("[%8.3f] %s: closed (reopening every %u ms)\n", (double)now / 1000.0, p->path,
               REOPEN_MS);
    }
    p->next_open_ms = now + REOPEN_MS;
}

static void port_try_open(dash_port_t *p, uint32_t now)
{
    if (!p->path || p->fd >= 0 || (int32_t)(now - p->next_open_ms) < 0) {
        return;
    }
    p->next_open_ms = now + REOPEN_MS;
    p->fd = link_tty_open(p->path);
    if (p->fd >= 0) {
        link_line_reset(&p->line);
        link_tx_init(&p->tx, port_write, p);
        printf("[%8.3f] %s: opened\n", (double)now / 1000.0, p->path);
    }
}

static void match_rep(dash_app_t *a);

static void port_read(dash_app_t *a, int idx, uint32_t now)
{
    dash_port_t *p = &a->port[idx];
    uint8_t rx[512];

    if (p->fd < 0) {
        return;
    }
    for (;;) {
        const ssize_t n = read(p->fd, rx, sizeof rx);
        if (n == 0 || (n < 0 && (errno == EAGAIN || errno == EINTR))) {
            /* Raw tty with VMIN=0: 0 means "nothing yet". A pty whose master
             * closed reads 0 (or EIO) and reports POLLHUP. */
            struct pollfd pf = { p->fd, POLLIN, 0 };
            if (n == 0 && poll(&pf, 1, 0) == 1 && (pf.revents & POLLHUP)) {
                port_close(p, now);
            }
            return;
        }
        if (n < 0) {                       /* EIO: the node is gone */
            port_close(p, now);
            return;
        }
        size_t off = 0;
        while (off < (size_t)n) {
            size_t used = 0;
            const char *line = link_line_feed(&p->line, rx + off, (size_t)n - off, &used);
            off += used;
            if (line) {
                dash_on_line(&a->d, (dash_link_id_t)idx, line, now);
                match_rep(a);
            }
        }
    }
}

static void send_line(dash_app_t *a, int idx, const char *line, size_t n)
{
    dash_port_t *p = &a->port[idx];
    if (p->fd >= 0 && n) {
        (void)link_tx_send(&p->tx, line, n);
    }
}

/* ---------------------------------------------------------------- console */

static const char *link_name(int i)
{
    return i == DASH_LINK_BMS ? "bms" : i == DASH_LINK_COOL_L ? "cool-l" : "cool-r";
}

static void send_cmd(dash_app_t *a, int idx, const char *cmd, uint32_t now);

static void console_cmd(dash_app_t *a, const char *line, uint32_t now)
{
    int idx;
    switch (line[0]) {
    case 'l': idx = DASH_LINK_COOL_L; break;
    case 'r': idx = DASH_LINK_COOL_R; break;
    case 'b': idx = DASH_LINK_BMS; break;
    default:
        printf("usage: l|r|b <cmd>\n");
        return;
    }
    if (line[1] != ' ' || !line[2]) {
        printf("usage: l|r|b <cmd>\n");
        return;
    }
    send_cmd(a, idx, line + 2, now);
}

/* Send one console command to a node and track its reply. */
static void send_cmd(dash_app_t *a, int idx, const char *cmd, uint32_t now)
{
    char buf[LINK_LINE_MAX];
    uint32_t id = 0;
    const size_t n = dash_cmd_line(&a->d, cmd, buf, sizeof buf, &id);
    if (n == 0 || a->port[idx].fd < 0) {
        printf("%s: not sent\n", link_name(idx));
        return;
    }
    send_line(a, idx, buf, n);
    for (int i = 0; i < MAX_PENDING; i++) {
        if (!a->pend[i].active) {
            a->pend[i] = (pending_t){ true, id, (dash_link_id_t)idx, now };
            return;
        }
    }
    printf("too many pending commands\n");
}

static void console_poll(dash_app_t *a, uint32_t now)
{
    /* stdin stays blocking (it may be the shared tty): read only after poll
     * says readable, one read per pass. */
    if (!a->stdin_open) {
        return;
    }
    struct pollfd pf = { STDIN_FILENO, POLLIN, 0 };
    if (poll(&pf, 1, 0) <= 0) {
        return;
    }
    char chunk[128];
    const ssize_t n = read(STDIN_FILENO, chunk, sizeof chunk);
    if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) {
        a->stdin_open = false;
        return;
    }
    for (ssize_t i = 0; i < n; i++) {
        const char c = chunk[i];
        if (c == '\n') {
            a->con[a->con_len] = '\0';
            a->con_len = 0;
            if (a->con_overflow) {
                a->con_overflow = false;
                printf("error: line too long, ignored\n");
            } else if (a->con[0]) {
                console_cmd(a, a->con, now);
            }
            fflush(stdout);
        } else if (c != '\r') {
            if (a->con_len < sizeof a->con - 1) {
                a->con[a->con_len++] = c;
            } else {
                a->con_overflow = true;
            }
        }
    }
}

/* Match a new rep to its pending command. Call after every dash_on_line:
 * last_rep holds only the latest. */
static void match_rep(dash_app_t *a)
{
    const dash_rep_t *r = &a->d.last_rep;
    if (r->seq != a->seen_rep) {
        a->seen_rep = r->seq;
        for (int i = 0; i < MAX_PENDING; i++) {
            pending_t *p = &a->pend[i];
            if (p->active && p->id == r->id && p->link == r->from) {
                printf("rc=%d %s\n", r->rc, r->text);
                fflush(stdout);
                p->active = false;
            }
        }
    }
}

static void expire_pending(dash_app_t *a, uint32_t now)
{
    for (int i = 0; i < MAX_PENDING; i++) {
        pending_t *p = &a->pend[i];
        if (p->active && (uint32_t)(now - p->sent_ms) >= LINK_CMD_TIMEOUT_MS) {
            printf("timeout\n");
            fflush(stdout);
            p->active = false;
        }
    }
}


/* One pass of the dashboard: links in, state, screen, links out. */
static void step(dash_app_t *a, uint32_t now)
{
    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        port_try_open(&a->port[i], now);
        if (a->port[i].fd >= 0) {
            link_tx_poll(&a->port[i].tx);
        }
        port_read(a, i, now);
    }
    console_poll(a, now);
    for (int side = 0; side < 2; side++) {
        const char *cmd = dash_take_cmd(&a->d, side);   /* a long press on a gauge */
        if (cmd != NULL) {
            printf("%c %s\n", side == 0 ? 'l' : 'r', cmd);
            send_cmd(a, DASH_LINK_COOL_L + side, cmd, now);
            fflush(stdout);
        }
    }
    dash_tick(&a->d, now);
    expire_pending(a, now);
    dash_ui_update(&a->d, now);

    if ((int32_t)(now - a->next_hb_ms) >= 0) {
        char buf[256];
        a->next_hb_ms = now + LINK_HB_PERIOD_MS;
        const size_t n = dash_hb_line(&a->d, buf, sizeof buf);
        for (int i = 0; i < DASH_LINK_COUNT; i++) {
            send_line(a, i, buf, n);
        }
    }
}

/* ---------------------------------------------------------------- public */

void dash_loop_init(const char *const paths[DASH_LINK_COUNT], uint32_t now)
{
    dash_app_t *a = &g_app;
    memset(a, 0, sizeof *a);
    dash_init(&a->d, now);
    a->stdin_open = true;
    a->next_hb_ms = now;
    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        a->port[i].path = paths[i];
        a->port[i].fd = -1;
        a->port[i].next_open_ms = now;
        link_line_init(&a->port[i].line, a->port[i].buf, sizeof a->port[i].buf);
        link_tx_init(&a->port[i].tx, port_write, &a->port[i]);
    }
}

dash_state_t *dash_loop_state(void) { return &g_app.d; }

void dash_loop_step(uint32_t now) { step(&g_app, now); }

void dash_loop_close(void)
{
    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        if (g_app.port[i].fd >= 0) {
            close(g_app.port[i].fd);
            g_app.port[i].fd = -1;
        }
    }
}
