/*
 * Host GUI simulator.
 *
 * Runs the real UI against the real poller and decoder, over a real CAN socket.
 * The only thing that is not the device is the display backend and the clock.
 *
 *     ./build/sim [interface]        (default vcan0)
 *
 * Keys:  n = KEY short press (next page)
 *        N = KEY long press  (cell detail)
 *        q / Esc = quit
 *
 * For unattended capture (screenshots, regression checks):
 *   SIM_SCRIPT="3000:n,1500:n,1500:N"   time_ms:key pairs, applied in order
 *   SIM_SHOT_DIR=shots                  write a PPM after each scripted step
 *   SIM_QUIT_MS=12000                   exit after this long
 *   SIM_WIFI=up3 | down                 show the Wi-Fi corner icon (the GUI
 *                                       sim has no network of its own)
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bms_model.h"
#include "sim_can.h"
#include "lvgl.h"
#include "poller.h"
#include "esp32kit/sdl_display.h"
#include "sim_script.h"
#include "ui.h"

static volatile sig_atomic_t g_stop;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static uint32_t tick_cb(void) { return host_millis(); }

static system_model_t *g_model;

static void on_key(char key, void *ctx)
{
    (void)ctx;
    ui_input(key == 'N' ? UI_KEY_LONG : UI_KEY_SHORT);
}

static void script_prepare(void *ctx)
{
    (void)ctx;
    ui_update(g_model);
    lv_timer_handler();
}

static const char *script_tag(void *ctx)
{
    (void)ctx;
    return ui_cells_open() ? "cells" : "page";
}

static bool script_shot(const char *path, bool final, void *ctx)
{
    (void)ctx;
    const bool ok = sim_screenshot(path);
    if (final) {
        printf("shot %s\n", path);
    } else {
        printf("shot %s (page %d, cells %d)\n", path, (int)ui_current_page(),
               (int)ui_cells_open());
    }
    return ok;
}

int main(int argc, char **argv)
{
    const char *ifname = argc > 1 ? argv[1] : "vcan0";

    can_link_t link;
    if (!can_socketcan_open(&link, ifname, &BMS_DALY_FILTER)) {
        return 1;
    }
    signal(SIGINT, on_sigint);

    lv_init();
    lv_tick_set_cb(tick_cb);
    const sim_display_cfg_t dcfg = {
        .title       = "Daly BMS monitor - ESP32-S3-RLCD-4.2",
        .hor_res     = UI_HOR_RES,
        .ver_res     = UI_VER_RES,
        .visible_w   = UI_VISIBLE_W,
        .visible_h   = UI_VER_RES,
        .zoom        = 2,
        .px_is_paper = ui_px_is_paper,
        .round_mask  = false,
    };
    if (sim_display_init(&dcfg) == NULL) {
        return 1;
    }
    ui_init();
    const char *wifi = getenv("SIM_WIFI");
    if (wifi && strncmp(wifi, "up", 2) == 0) {
        ui_set_wifi(UI_WIFI_UP, (uint8_t)atoi(wifi + 2));
    } else if (wifi && strcmp(wifi, "down") == 0) {
        ui_set_wifi(UI_WIFI_DOWN, 0);
    }

    system_model_t model;
    poller_t poller;
    bms_model_init(&model);
    poller_init(&poller, &model, poller_default_cfg());

    printf("sim: %s   keys: n = next page, N = cell detail, q = quit\n", ifname);

    /* Optional unattended script - see the header comment. */
    sim_script_t script;
    sim_script_init(&script);
    const sim_script_hooks_t hooks = {
        .prepare = script_prepare,
        .tag     = script_tag,
        .shot    = script_shot,
        .on_key  = on_key,
    };
    g_model = &model;

    uint32_t last_ui = 0;

    while (!g_stop && sim_poll_events(on_key, NULL)) {
        const uint32_t now = host_millis();

        can_frame_out_t tx;
        if (poller_tick(&poller, now, &tx)) {
            bms_can_send(&link, &tx);
        }

        uint32_t id;
        uint8_t data[8], len;
        while (bms_can_recv_ext(&link, &id, data, &len)) {
            poller_on_frame(&poller, id, data, len, now);
        }

        /* The panel is reflective and slow. Pushing the model into the widgets
         * more than about twice a second buys nothing and smears the display. */
        if (now - last_ui >= 500) {
            last_ui = now;
            ui_update(&model);
        }

        if (!sim_script_step(&script, now, &hooks, NULL)) {
            break;
        }

        lv_timer_handler();
        sleep_ms(5);
    }

    can_socketcan_close(&link);
    sim_deinit();
    return 0;
}
