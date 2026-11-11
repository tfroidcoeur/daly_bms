/*
 * CM5 dashboard on Linux: LVGL DRM/KMS display and evdev touch.
 *
 *     lier-dash --drm /dev/dri/card1 --touch /dev/input/by-id/<usb-touch> \
 *               --bms /dev/ttyAMA0 --cool-l /dev/ttyAMA2 --cool-r /dev/ttyAMA4
 *
 * The resolution is the DRM mode. A link without a path stays down; a tty that
 * cannot be opened is retried every second. The stdin console (l|r|b <cmd>) works
 * over SSH; with stdin at EOF (systemd) it is simply off. SIGTERM / SIGINT stop
 * the loop and leave cleanly (or, if the display is stuck in a flip, within 2 s).
 */
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "can_socketcan.h"   /* host_millis */
#include "dash_loop.h"
#include "dash_ui.h"
#include "lvgl.h"

static volatile sig_atomic_t g_stop;

/* Ask the loop to stop. LVGL's DRM driver waits for the page flip with an
 * endless poll() that it restarts on EINTR, so a stuck flip would ignore this:
 * the alarm (default action: terminate) guarantees the process ends anyway. */
static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
    alarm(2);
}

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

static void usage(const char *prog)
{
    fprintf(stderr, "usage: %s --drm DEV [--touch DEV] [--bms TTY] [--cool-l TTY] [--cool-r TTY]\n",
            prog);
}

int main(int argc, char **argv)
{
    const char *drm = "/dev/dri/card0", *touch = NULL;
    const char *paths[DASH_LINK_COUNT] = { NULL, NULL, NULL };

    for (int i = 1; i < argc; i++) {
        const bool has_val = i + 1 < argc;
        if (strcmp(argv[i], "--drm") == 0 && has_val) {
            drm = argv[++i];
        } else if (strcmp(argv[i], "--touch") == 0 && has_val) {
            touch = argv[++i];
        } else if (strcmp(argv[i], "--bms") == 0 && has_val) {
            paths[DASH_LINK_BMS] = argv[++i];
        } else if (strcmp(argv[i], "--cool-l") == 0 && has_val) {
            paths[DASH_LINK_COOL_L] = argv[++i];
        } else if (strcmp(argv[i], "--cool-r") == 0 && has_val) {
            paths[DASH_LINK_COOL_R] = argv[++i];
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;              /* no SA_RESTART: sleeps wake up */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);

    dash_loop_init((const char *const *)paths, host_millis());

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *disp = lv_linux_drm_create();
    if (disp == NULL || lv_linux_drm_set_file(disp, drm, -1) != LV_RESULT_OK) {
        fprintf(stderr, "lier-dash: cannot open the DRM device %s\n", drm);
        return 1;
    }
    if (touch != NULL) {                    /* before dash_ui_create: it sets the long press */
        lv_indev_t *in = lv_evdev_create(LV_INDEV_TYPE_POINTER, touch);
        if (in == NULL) {
            fprintf(stderr, "lier-dash: cannot open the touch device %s\n", touch);
            return 1;
        }
        lv_indev_set_long_press_time(in, DASH_LONG_PRESS_MS);
    } else {
        fprintf(stderr, "lier-dash: no --touch, running without input\n");
    }
    dash_ui_create(lv_screen_active(), dash_loop_state(), on_ui_input, NULL);

    printf("lier-dash: %dx%d on %s; console: l|r|b <cmd>\n",
           (int)lv_display_get_horizontal_resolution(disp),
           (int)lv_display_get_vertical_resolution(disp), drm);
    while (!g_stop) {
        dash_loop_step(host_millis());
        lv_timer_handler();
        sleep_ms(5);
    }

    printf("lier-dash: stopping\n");
    dash_loop_close();
    lv_deinit();
    return 0;
}
