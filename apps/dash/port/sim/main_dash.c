/*
 * Host GUI simulator of the CM5 dashboard.
 *
 *     sim_dash [--res 1920x720] [--zoom N] --bms PATH --cool-l PATH --cool-r PATH
 *
 * Each PATH is a node's pty (sim_bms_node / sim_cooler_node --link PATH). A
 * missing path leaves that link down; an unreadable one is reopened every second.
 *
 * SIM_SCRIPT keys: l / r tap left / right, c tap centre, C long press on the
 * centre. The mouse is the touch screen; q / Esc quit.
 *
 * stdin console: "l <cmd>", "r <cmd>", "b <cmd>" send <cmd> to the cooling L,
 * cooling R or BMS node and print "rc=<n> <text>" when its reply arrives, or
 * "timeout".
 *
 * Unattended: SIM_SCRIPT, SIM_SHOT_DIR, SIM_QUIT_MS (see lib/host/sim_script.h).
 *
 * The loop body (loop_step and what it calls) holds no SDL setup, so it can move
 * to a shared dash loop.
 */
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "can_socketcan.h"   /* host_millis */
#include "dash_state.h"
#include "dash_ui.h"
#include "link_line.h"
#include "link_proto.h"
#include "link_tty.h"
#include "link_tx.h"
#include "lvgl.h"
#include "sdl_display.h"
#include "sim_script.h"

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
static volatile sig_atomic_t g_stop;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static uint32_t tick_cb(void) { return host_millis(); }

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
    char buf[LINK_LINE_MAX];
    uint32_t id = 0;
    const size_t n = dash_cmd_line(&a->d, line + 2, buf, sizeof buf, &id);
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

/* ---------------------------------------------------------------- loop body */

static void on_ui_input(dash_input_t in, void *ctx)
{
    (void)ctx;
    dash_input(&g_app.d, in, host_millis());
}

static void on_key(char key, void *ctx)
{
    (void)ctx;
    switch (key) {
    case 'l': on_ui_input(DASH_IN_TAP_LEFT, NULL); break;
    case 'r': on_ui_input(DASH_IN_TAP_RIGHT, NULL); break;
    case 'c': on_ui_input(DASH_IN_TAP_CENTRE, NULL); break;
    case 'C': on_ui_input(DASH_IN_LONG_CENTRE, NULL); break;
    default: break;
    }
}

/* One pass of the dashboard: links in, state, screen, links out. */
static void loop_step(dash_app_t *a, uint32_t now)
{
    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        port_try_open(&a->port[i], now);
        if (a->port[i].fd >= 0) {
            link_tx_poll(&a->port[i].tx);
        }
        port_read(a, i, now);
    }
    console_poll(a, now);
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

/* ---------------------------------------------------------------- SDL glue */

static void script_prepare(void *ctx)
{
    (void)ctx;
    dash_ui_update(&g_app.d, host_millis());
    lv_timer_handler();
}

static const char *script_tag(void *ctx)
{
    (void)ctx;
    static char tag[24];
    const char *t = dash_ui_centre_title();
    size_t j = 0;
    for (size_t i = 0; t && t[i] && j < sizeof tag - 1; i++) {
        tag[j++] = t[i] == ' ' ? '-' : (char)((t[i] >= 'A' && t[i] <= 'Z') ? t[i] + 32 : t[i]);
    }
    tag[j] = '\0';
    return tag;
}

static bool script_shot(const char *path, bool final, void *ctx)
{
    (void)ctx;
    const bool ok = sim_screenshot(path);
    printf("shot %s%s\n", path, final ? "" : " (scripted step)");
    fflush(stdout);
    return ok;
}

int main(int argc, char **argv)
{
    int w = 1920, h = 720, zoom = 1;
    const char *paths[DASH_LINK_COUNT] = { NULL, NULL, NULL };

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--res") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &w, &h) != 2 || w < 320 || h < 240) {
                fprintf(stderr, "bad --res\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--zoom") == 0 && i + 1 < argc) {
            zoom = atoi(argv[++i]);
            if (zoom < 1) {
                zoom = 1;
            }
        } else if (strcmp(argv[i], "--bms") == 0 && i + 1 < argc) {
            paths[DASH_LINK_BMS] = argv[++i];
        } else if (strcmp(argv[i], "--cool-l") == 0 && i + 1 < argc) {
            paths[DASH_LINK_COOL_L] = argv[++i];
        } else if (strcmp(argv[i], "--cool-r") == 0 && i + 1 < argc) {
            paths[DASH_LINK_COOL_R] = argv[++i];
        } else {
            fprintf(stderr, "usage: %s [--res WxH] [--zoom N] --bms PATH --cool-l PATH --cool-r PATH\n",
                    argv[0]);
            return 2;
        }
    }

    signal(SIGINT, on_sigint);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);

    dash_app_t *a = &g_app;
    const uint32_t t0 = host_millis();
    dash_init(&a->d, t0);
    a->stdin_open = true;
    a->next_hb_ms = t0;
    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        a->port[i].path = paths[i];
        a->port[i].fd = -1;
        a->port[i].next_open_ms = t0;
        link_line_init(&a->port[i].line, a->port[i].buf, sizeof a->port[i].buf);
        link_tx_init(&a->port[i].tx, port_write, &a->port[i]);
    }

    lv_init();
    lv_tick_set_cb(tick_cb);
    const sim_display_cfg_t dcfg = {
        .title = "CM5 dashboard", .hor_res = w, .ver_res = h,
        .visible_w = w, .visible_h = h, .zoom = zoom,
        .px_is_paper = NULL, .round_mask = false,
    };
    if (sim_display_init(&dcfg) == NULL) {
        return 1;
    }
    sim_display_add_pointer();      /* before dash_ui_create: it sets the long press */
    dash_ui_create(lv_screen_active(), &a->d, on_ui_input, NULL);

    sim_script_t script;
    sim_script_init(&script);
    const sim_script_hooks_t hooks = {
        .prepare = script_prepare, .tag = script_tag,
        .shot = script_shot, .on_key = on_key,
    };

    printf("sim_dash: %dx%d; console: l|r|b <cmd>; mouse = touch, q = quit\n", w, h);
    uint32_t base = 0;
    bool have_base = false;
    while (!g_stop && sim_poll_events(on_key, NULL)) {
        const uint32_t now = host_millis();
        if (!have_base) {           /* script steps and SIM_QUIT_MS count from here */
            base = now;
            have_base = true;
        }
        loop_step(a, now);
        if (!sim_script_step(&script, now - base, &hooks, NULL)) {
            break;
        }
        lv_timer_handler();
        sleep_ms(5);
    }

    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        if (a->port[i].fd >= 0) {
            close(a->port[i].fd);
        }
    }
    sim_deinit();
    return 0;
}
