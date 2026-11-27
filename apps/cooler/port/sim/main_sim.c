/*
 * Host GUI simulator of the cooler.
 *
 * The real state machine, alarm logic and UI, fed by a real CAN socket (feed it with
 * tools/sevcon_sim.py). Only the display backend and the clock are not the device.
 *
 *     ./build/sim_cooler [interface]        (default vcan0)
 *
 * Keys:  d or t = tap (acknowledge an alarm, else toggle the detail page)
 *        q / Esc = quit.   A mouse click anywhere is a tap as well.
 *
 * stdin is the console (cfg show, cfg set, out on, status, help ...).
 * stdout logs every pump/fan change and every alarm change.
 *
 * For unattended capture: SIM_SCRIPT, SIM_SHOT_DIR, SIM_QUIT_MS (see lib/host/sim_script.h).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "alarm_state.h"
#include "can_socketcan.h"
#include "esp32kit/cmd.h"
#include "cooler.h"
#include "cooler_cmd.h"
#include "lvgl.h"
#include "esp32kit/sdl_display.h"
#include "sevcon_tpdo.h"
#include "sim_script.h"
#include "ui_cooler.h"

#define SIM_RES 720

static volatile sig_atomic_t g_stop;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static uint32_t tick_cb(void) { return host_millis(); }

static cooler_cfg_t   g_cfg;
static cooler_t       g_cooler;
static alarm_state_t  g_alarm;
static cooler_status_t g_st;
static can_link_t     g_link;
static ui_model_t     g_model;
static cooler_ui_t   *g_ui;
static char           g_label[64];
static bool           g_quit;

/* ---------------------------------------------------------------- console */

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

static cooler_cmd_ctx_t g_cmd_ctx = {
    .cfg = &g_cfg, .cooler = &g_cooler,
    .print = con_print, .persist = NULL, .now_ms = con_now, .user = NULL,
};
static const cmd_t *g_cmds;
static size_t       g_ncmds;

static bool g_stdin_open = true;
static char g_line[256];
static size_t g_line_len;
static bool g_line_overflow;  /* current line exceeded g_line: discard it */

static void console_poll(void)
{
    char c;

    while (g_stdin_open) {
        const ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 0) {
            g_stdin_open = false;      /* EOF: keep running, stop reading */
        } else if (n < 0) {
            if (errno != EAGAIN && errno != EINTR) {
                g_stdin_open = false;
            }
            return;
        } else if (c == '\n') {
            g_line[g_line_len] = '\0';
            g_line_len = 0;
            if (g_line_overflow) {
                /* Never dispatch a truncated command (e.g. a cut-off cfg set). */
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

/* ---------------------------------------------------------------- log */

static const char *src_name(cooler_src_t s)
{
    switch (s) {
    case SRC_OK:          return "OK";
    case SRC_WAITING:     return "WAITING";
    case SRC_STALE:       return "STALE";
    case SRC_FAULT:       return "SENSOR FAULT";
    case SRC_BUS_OFF:     return "BUS OFF";
    case SRC_CFG_INVALID: return "CFG INVALID";
    }
    return "?";
}

static void log_output(uint32_t now, const char *name, bool on, bool is_pump)
{
    const cooler_status_t *st = &g_st;
    const cooler_ovr_t ovr = is_pump ? st->pump_ovr : st->fan_ovr;
    const int16_t t_on  = g_cfg.pump_on;    /* one threshold pair for pump and fan */
    const int16_t t_off = g_cfg.pump_off;
    char why[64];

    if (ovr != OVR_AUTO) {
        snprintf(why, sizeof why, "manual");
    } else if (st->src != SRC_OK || st->band == BAND_TOO_HOT) {
        const alarm_kind_t k = alarm_state_kind(&g_alarm);
        snprintf(why, sizeof why, "forced: %s",
                 k != ALARM_NONE ? alarm_kind_text(k)
                 : st->src != SRC_OK ? src_name(st->src) : "TOO HOT");
    } else if (on) {
        snprintf(why, sizeof why, "%d C >= %d", (int)st->motor_c, (int)t_on);
    } else {
        snprintf(why, sizeof why, "%d C <= %d", (int)st->motor_c, (int)t_off);
    }
    printf("[%8.3f] %s %-3s (%s)\n", (double)now / 1000.0, name, on ? "ON" : "OFF", why);
    fflush(stdout);
}

static void log_changes(uint32_t now)
{
    /* Baseline is OFF, so the boot-time fail-safe forced ON is logged too. */
    static bool pump = false, fan = false;
    static alarm_kind_t kind = ALARM_NONE;

    if (g_st.pump_on != pump) {
        pump = g_st.pump_on;
        log_output(now, "PUMP", pump, true);
    }
    if (g_st.fan_on != fan) {
        fan = g_st.fan_on;
        log_output(now, "FAN ", fan, false);
    }
    const alarm_kind_t k = alarm_state_kind(&g_alarm);
    if (k != kind) {
        kind = k;
        if (k == ALARM_NONE) {
            printf("[%8.3f] ALARM cleared\n", (double)now / 1000.0);
        } else {
            printf("[%8.3f] ALARM %s\n", (double)now / 1000.0, alarm_kind_text(k));
        }
        fflush(stdout);
    }
}

/* ---------------------------------------------------------------- UI glue */

static void build_model(uint32_t now)
{
    g_model.cfg       = &g_cfg;
    g_model.st        = &g_st;
    g_model.alarm     = &g_alarm;
    can_link_get_stats(&g_link, &g_model.can);
    g_model.bitrate   = 0;
    g_model.src_label = g_label;
    g_model.now_ms    = now;
}

static void do_tap(void)
{
    if (ui_cooler_tap(g_ui, &g_model) == UI_TAP_ACK) {
        alarm_state_ack(&g_alarm, host_millis());
    }
}

static void on_key(char key, void *ctx)
{
    (void)ctx;
    if (key == 'd' || key == 't') {
        do_tap();
    }
}

static void on_click(void *ctx)
{
    (void)ctx;
    do_tap();
}

static void script_prepare(void *ctx)
{
    (void)ctx;
    ui_cooler_update(g_ui, &g_model);
    lv_timer_handler();
}

static const char *script_tag(void *ctx)
{
    (void)ctx;
    if (ui_cooler_detail_shown(g_ui)) {
        return "detail";
    }
    return alarm_state_kind(&g_alarm) != ALARM_NONE ? "alarm" : "gauge";
}

static bool script_shot(const char *path, bool final, void *ctx)
{
    (void)ctx;
    const bool ok = sim_screenshot(path);
    printf("shot %s%s\n", path, final ? "" : " (scripted step)");
    fflush(stdout);
    return ok;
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
    const char *ifname = argc > 1 ? argv[1] : "vcan0";

    if (!can_socketcan_open(&g_link, ifname, NULL)) {
        return 1;
    }
    signal(SIGINT, on_sigint);
    setvbuf(stdout, NULL, _IOLBF, 0);

    /* O_NONBLOCK is set on the file description shared with the parent
     * shell's tty; restore it on every exit path. */
    g_stdin_fl = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (g_stdin_fl >= 0) {
        atexit(restore_stdin);
        fcntl(STDIN_FILENO, F_SETFL, g_stdin_fl | O_NONBLOCK);
    }

    cooler_cfg_defaults(&g_cfg);
    const uint32_t t0 = host_millis();
    cooler_init(&g_cooler, &g_cfg, t0);
    alarm_state_init(&g_alarm, &g_cfg);
    g_cmds = cooler_cmd_bind(&g_cmd_ctx, &g_ncmds);

    lv_init();
    lv_tick_set_cb(tick_cb);
    const sim_display_cfg_t dcfg = {
        .title       = "Cooler monitor",
        .hor_res     = SIM_RES,
        .ver_res     = SIM_RES,
        .visible_w   = SIM_RES,
        .visible_h   = SIM_RES,
        .zoom        = 1,
        .px_is_paper = NULL,
        .round_mask  = true,
    };
    if (sim_display_init(&dcfg) == NULL) {
        return 1;
    }
    sim_set_click_cb(on_click, NULL);
    sim_set_extra_key_cb(on_key, NULL);
    g_ui = ui_cooler_create(lv_screen_active(), &g_cfg, NULL);
    if (g_ui == NULL) {
        return 1;
    }

    snprintf(g_label, sizeof g_label, "%s - 0x%03lX", ifname, (unsigned long)g_cfg.cob_id);
    cooler_get_status(&g_cooler, t0, &g_st);
    build_model(t0);

    printf("sim_cooler: %s   keys: d/t = tap, q = quit; console on stdin\n", ifname);

    sim_script_t script;
    sim_script_init(&script);
    const sim_script_hooks_t hooks = {
        .prepare = script_prepare,
        .tag     = script_tag,
        .shot    = script_shot,
        .on_key  = on_key,
    };

    while (!g_stop && !g_quit && sim_poll_events(on_key, NULL)) {
        const uint32_t now = host_millis();

        const sevcon_tpdo_cfg_t tcfg = {
            .cob_id          = g_cfg.cob_id,
            .temp_offset     = g_cfg.temp_offset,
            .heatsink_offset = g_cfg.heatsink_offset,
        };
        can_frame_t f;
        while (can_link_recv(&g_link, &f)) {
            sevcon_sample_t s;
            if (sevcon_tpdo_decode(&f, &tcfg, &s)) {
                cooler_on_sample(&g_cooler, &s, now);
            }
        }

        console_poll();
        snprintf(g_label, sizeof g_label, "%s - 0x%03lX", ifname,
                 (unsigned long)g_cfg.cob_id);

        cooler_tick(&g_cooler, now);
        cooler_get_status(&g_cooler, now, &g_st);
        alarm_state_update(&g_alarm, &g_st, now);
        log_changes(now);

        build_model(now);
        ui_cooler_update(g_ui, &g_model);

        if (!sim_script_step(&script, now, &hooks, NULL)) {
            break;
        }
        lv_timer_handler();
        sleep_ms(5);
    }

    can_socketcan_close(&g_link);
    sim_deinit();
    return 0;
}
