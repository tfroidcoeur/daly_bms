/*
 * Host GUI simulator of the CM5 dashboard.
 *
 *     sim_dash [--res 1920x720] [--zoom N] --bms PATH --cool-l PATH --cool-r PATH
 *
 * Each PATH is a node's pty (sim_bms_node / sim_cooler_node --link PATH). A
 * missing path leaves that link down; an unreadable one is reopened every second.
 *
 * SIM_SCRIPT keys: l / r tap left / right, c tap centre, C long press on the
 * centre, L / R long press on the left / right gauge (pump + fan mode). The mouse is the touch screen; q / Esc quit.
 *
 * stdin console: "l <cmd>", "r <cmd>", "b <cmd>" send <cmd> to the cooling L,
 * cooling R or BMS node and print "rc=<n> <text>" when its reply arrives, or
 * "timeout".
 *
 * Unattended: SIM_SCRIPT, SIM_SHOT_DIR, SIM_QUIT_MS (see lib/host/sim_script.h).
 *
 * The loop itself is apps/dash/port/dash_loop.c, shared with the Linux port.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "can_socketcan.h"   /* host_millis */
#include "dash_loop.h"
#include "dash_ui.h"
#include "lvgl.h"
#include "esp32kit/sdl_display.h"
#include "sim_script.h"

static volatile sig_atomic_t g_stop;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static uint32_t tick_cb(void) { return host_millis(); }

static void on_ui_input(dash_input_t in, void *ctx)
{
    (void)ctx;
    dash_input(dash_loop_state(), in, host_millis());
}

static void on_key(char key, void *ctx)
{
    (void)ctx;
    switch (key) {
    case 'l': on_ui_input(DASH_IN_TAP_LEFT, NULL); break;
    case 'r': on_ui_input(DASH_IN_TAP_RIGHT, NULL); break;
    case 'c': on_ui_input(DASH_IN_TAP_CENTRE, NULL); break;
    case 'C': on_ui_input(DASH_IN_LONG_CENTRE, NULL); break;
    case 'L': on_ui_input(DASH_IN_LONG_LEFT, NULL); break;
    case 'R': on_ui_input(DASH_IN_LONG_RIGHT, NULL); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- SDL glue */

static void script_prepare(void *ctx)
{
    (void)ctx;
    dash_ui_update(dash_loop_state(), host_millis());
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

    const uint32_t t0 = host_millis();
    dash_loop_init((const char *const *)paths, t0);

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
    dash_ui_create(lv_screen_active(), dash_loop_state(), on_ui_input, NULL);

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
        dash_loop_step(now);
        if (!sim_script_step(&script, now - base, &hooks, NULL)) {
            break;
        }
        lv_timer_handler();
        sleep_ms(5);
    }

    dash_loop_close();
    sim_deinit();
    return 0;
}
