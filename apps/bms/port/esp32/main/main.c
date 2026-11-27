/*
 * Daly BMS monitor - ESP32-S3-RLCD-4.2 firmware.
 *
 * Polls three Daly BMS units over one shared CAN bus and draws them on the
 * 300 x 400 reflective panel. core/ and ui/ are the same sources the host
 * simulator builds; only this file, board.c and bms_can.c are device-specific.
 *
 * Three build modes, chosen under "Daly BMS monitor" in idf.py menuconfig:
 *
 *   normal     - poll and display.
 *   logger     - dump every transmitted and received frame over USB serial and
 *                draw nothing. Use this FIRST on real hardware to validate the
 *                field layouts in docs/bms/hardware/daly-can-protocol.md before
 *                trusting the display.
 *   loop test  - bit-bang the transceiver with TWAI switched off, to find out
 *                why the bus is silent. See can_loop_test() below.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "bms_model.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "lvgl.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "poller.h"
#include "bms_can.h"
#include "ui.h"
#include "virtual_bms.h"
#include "run_remote.h"

static const char *TAG = "bms";

/* The reflective panel is slow; twice a second is as fast as it is worth
 * pushing new values into the widgets. */
#define UI_UPDATE_MS 500

/* The bank as one Victron battery (0x355/0x356) for the winch controller. */
#ifdef CONFIG_BMS_VICTRON
#define VBMS_ENABLED true
#else
#define VBMS_ENABLED false
#endif

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

#ifdef CONFIG_BMS_RAW_LOGGER

/*
 * Bring-up mode: ask each pack for everything and print exactly what comes
 * back, so the decode table can be checked against Daly's own app.
 */
static void raw_logger(void)
{
    system_model_t model;
    poller_t poller;

    bms_model_init(&model);
    poller_init(&poller, &model, poller_default_cfg());

    ESP_LOGI(TAG, "raw frame logger - validate before trusting the UI");

    while (true) {
        const uint32_t now = now_ms();

        can_frame_out_t tx;
        if (poller_tick(&poller, now, &tx)) {
            twai_link_send(tx.id, tx.ext, tx.data, tx.len);
            printf("TX %08" PRIX32 "\n", tx.id);
        }

        uint32_t id;
        uint8_t data[8], len;
        while (twai_link_recv(&id, data, &len)) {
            /* Only the bytes the frame actually carried - this dump is what the
             * decode table gets checked against, so padding would be a lie. */
            printf("RX %08" PRIX32 " [%u]", id, len);
            for (uint8_t i = 0; i < len; i++) {
                printf(" %02X", data[i]);
            }
            printf("\n");
            poller_on_frame(&poller, id, data, len, now);
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

#endif /* CONFIG_BMS_RAW_LOGGER */

#ifdef CONFIG_BMS_CAN_LOOP_TEST

/*
 * Why this exists.
 *
 * Every board-side CAN fault looks the same through TWAI. A transceiver with
 * no 3V3, a transceiver whose Rs is left floating (so its driver never
 * enables), CANH/CANL not reaching the bus, and TX/RX wired to each other's
 * pins ALL produce the same symptom: the controller transmits, cannot read its
 * own bits back, and reports bus errors at roughly the bit rate. The error
 * code capture register would tell them apart, but ESP-IDF does not surface it.
 *
 * So take TWAI out of the picture and walk a level around the loop by hand:
 *
 *     TX pin -> transceiver D -> CANH/CANL -> transceiver R -> RX pin
 *
 * A pass means the entire board-side chain is good and the fault is further
 * out - the cable, or the far node. A fail says which half is broken.
 */

static void pin_out(int pin)
{
    const gpio_config_t c = {
        .pin_bit_mask = 1ULL << pin,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&c));
}

static void pin_in(int pin, gpio_pullup_t up, gpio_pulldown_t down)
{
    const gpio_config_t c = {
        .pin_bit_mask = 1ULL << pin,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = up,
        .pull_down_en = down,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&c));
}

/* True when `in` follows `out` in both directions, i.e. the loop is closed. */
static bool loop_follows(int out, int in)
{
    pin_out(out);
    pin_in(in, GPIO_PULLUP_DISABLE, GPIO_PULLDOWN_DISABLE);

    gpio_set_level(out, 0);                 /* dominant */
    esp_rom_delay_us(200);
    const int saw_low = gpio_get_level(in);

    gpio_set_level(out, 1);                 /* recessive */
    esp_rom_delay_us(200);
    const int saw_high = gpio_get_level(in);

    /* Leave the bus released rather than held dominant. */
    pin_in(out, GPIO_PULLUP_DISABLE, GPIO_PULLDOWN_DISABLE);

    ESP_LOGI(TAG, "  GPIO%d low  -> GPIO%d reads %d   (want 0)", out, in, saw_low);
    ESP_LOGI(TAG, "  GPIO%d high -> GPIO%d reads %d   (want 1)", out, in, saw_high);
    return saw_low == 0 && saw_high == 1;
}

/*
 * Is anything outside the chip holding this pin, or does it just follow
 * whichever internal pull we enable? A pin that tracks the pull is connected
 * to nothing that drives.
 */
static bool externally_driven(int pin)
{
    pin_in(pin, GPIO_PULLUP_ENABLE, GPIO_PULLDOWN_DISABLE);
    esp_rom_delay_us(500);
    const int with_pullup = gpio_get_level(pin);

    pin_in(pin, GPIO_PULLUP_DISABLE, GPIO_PULLDOWN_ENABLE);
    esp_rom_delay_us(500);
    const int with_pulldown = gpio_get_level(pin);

    pin_in(pin, GPIO_PULLUP_DISABLE, GPIO_PULLDOWN_DISABLE);

    const bool driven = with_pullup == with_pulldown;
    ESP_LOGI(TAG, "  GPIO%d: pull-up reads %d, pull-down reads %d  -> %s",
             pin, with_pullup, with_pulldown, driven ? "driven" : "FLOATING");
    return driven;
}

/* One pass over one transceiver: TX drives its D, RX reads its R. */
static void loop_test_pair(const char *name, gpio_num_t tx, gpio_num_t rx)
{
    ESP_LOGI(TAG, "-------- %s", name);

    const bool rx_driven = externally_driven(rx);

    ESP_LOGI(TAG, "forward, TX GPIO%d -> RX GPIO%d:", tx, rx);
    const bool forward_ok = loop_follows(tx, rx);
    if (forward_ok) {
        ESP_LOGI(TAG, "PASS: the loop is closed and the right way round.");
        ESP_LOGI(TAG, "      Transceiver powered, Rs grounded, bus wired.");
        ESP_LOGI(TAG, "      A silent bus now means the cable or the far node.");
    } else if (!rx_driven) {
        ESP_LOGE(TAG, "FAIL: GPIO%d floats - nothing is driving it.",
                 rx);
        ESP_LOGE(TAG, "      Check, in this order: 3V3 on the transceiver,");
        ESP_LOGE(TAG, "      Rs tied to GND, then CRX/R reaching GPIO%d.",
                 rx);
    } else {
        /*
         * Driven but unmoving. Which level it is stuck at says which half
         * of the transceiver is unhappy, and they need different fixes.
         */
        pin_in(rx, GPIO_PULLUP_DISABLE, GPIO_PULLDOWN_DISABLE);
        const int stuck = gpio_get_level(rx);

        ESP_LOGE(TAG, "FAIL: GPIO%d is stuck %s and does not follow GPIO%d.",
                 rx, stuck ? "HIGH" : "LOW", tx);
        if (stuck == 0) {
            ESP_LOGE(TAG, "      Stuck low = the receiver sees the bus as");
            ESP_LOGE(TAG, "      permanently DOMINANT. Something holds CANH");
            ESP_LOGE(TAG, "      above CANL - most often CANL shorted to GND");
            ESP_LOGE(TAG, "      (RJ45 pins 2 and 3 are adjacent), or CANH");
            ESP_LOGE(TAG, "      shorted to 3V3. Measure CANL-to-GND: it");
            ESP_LOGE(TAG, "      should be kilohms, not zero.");
        } else {
            ESP_LOGE(TAG, "      Stuck high = the receiver sees the bus as");
            ESP_LOGE(TAG, "      permanently recessive, so the driver is not");
            ESP_LOGE(TAG, "      reaching it: check Rs to GND, then that");
            ESP_LOGE(TAG, "      CANH/CANL leave the transceiver at all.");
        }
    }

    /*
     * Whatever the forward direction did, if it failed, try it reversed.
     * A swap makes our TX drive the transceiver's R output, so the RX pin
     * reads as "driven" rather than floating - which means a swap can look
     * like any of the failures above and has to be tested for explicitly.
     *
     * Safe only because we are here at all: the forward test has already
     * failed, so the pins are not wired the way we expect.
     */
    if (!forward_ok) {
        ESP_LOGI(TAG, "retrying reversed, in case CTX/CRX are swapped:");
        if (loop_follows(rx, tx)) {
            ESP_LOGE(TAG, "SWAPPED: the loop closes with the pins reversed.");
            ESP_LOGE(TAG, "         Move CTX/D to GPIO%d and CRX/R to GPIO%d.",
                     tx, rx);
        } else {
            ESP_LOGI(TAG, "  not a swap - reversed does not work either.");
        }
    }

    /*
     * Then hold each bus level long enough to meter. Resistance readings
     * only prove a path exists inside your own cable; this puts a real
     * differential on the wire, so it can be followed to any point in it -
     * including the far plug, unplugged from the adapter.
     */
    ESP_LOGW(TAG, "holding DOMINANT for 6 s - expect CANH ~3.5 V, CANL ~1.5 V");
    pin_out(tx);
    gpio_set_level(tx, 0);
    vTaskDelay(pdMS_TO_TICKS(6000));

    ESP_LOGW(TAG, "holding RECESSIVE for 6 s - expect both ~2.5 V");
    gpio_set_level(tx, 1);
    vTaskDelay(pdMS_TO_TICKS(6000));

    pin_in(tx, GPIO_PULLUP_DISABLE, GPIO_PULLDOWN_DISABLE);
}

static void can_loop_test(void)
{
    ESP_LOGI(TAG, "CAN transceiver loop test - TWAI is not started at all.");
    board_can_standby(false);   /* Rs low: normal mode, if Rs is wired to the MCU */
    ESP_LOGI(TAG, "Expecting GPIO%d -> transceiver CTX/D, GPIO%d <- CRX/R.",
             BOARD_CAN_TX, BOARD_CAN_RX);
#ifdef CONFIG_BMS_VICTRON_SEPARATE_BUS
    ESP_LOGI(TAG, "And on the Victron bus GPIO%d -> CTX/D, GPIO%d <- CRX/R.",
             BOARD_VICTRON_TX, BOARD_VICTRON_RX);
#endif

    while (true) {
        loop_test_pair("packs", BOARD_CAN_TX, BOARD_CAN_RX);
        vTaskDelay(pdMS_TO_TICKS(1000));
#ifdef CONFIG_BMS_VICTRON_SEPARATE_BUS
        loop_test_pair("victron", BOARD_VICTRON_TX, BOARD_VICTRON_RX);
        vTaskDelay(pdMS_TO_TICKS(1000));
#endif
    }
}

#endif /* CONFIG_BMS_CAN_LOOP_TEST */

#ifdef CONFIG_BMS_VICTRON_DEMO
/*
 * Bench demo for the Victron bus: three made-up packs through the real
 * virtual BMS, so an adapter on that bus sees genuine 0x355/0x356 frames with
 * no packs connected. SoC ramps so the frames visibly change.
 */
static void victron_demo(void)
{
    ESP_LOGW(TAG, "VICTRON DEMO build - fixed values, not a real battery");
    board_can_standby(false);
    if (!twai_link_start()) {
        ESP_LOGE(TAG, "CAN did not come up; check the transceiver wiring");
    }
    static system_model_t m;
    bms_model_init(&m);
    vbms_t v;
    vbms_init(&v, true);
    uint16_t soc = 500;
    for (;;) {
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        for (int i = 0; i < BMS_PACK_COUNT; i++) {
            bms_pack_t *p = &m.pack[i];
            p->online            = true;
            p->last_seen_ms      = now;
            p->soc_valid         = true;
            p->pack_mv           = 52400;
            p->pack_ma           = -12500;
            p->soc_pct_x10       = soc;
            p->temp_minmax_valid = true;
            p->temp_min_c        = 21;
            p->temp_max_c        = 23;
        }
        can_frame_out_t f[VBMS_MAX_FRAMES];
        const uint8_t n = vbms_tick(&v, &m, now, f);
        if (n) {
            const bool ok = twai_link_send_victron(f, n);
            for (uint8_t i = 0; i < n; i++) {
                ESP_LOGI(TAG, "%s %03" PRIX32 " %02X %02X %02X %02X %02X %02X %02X %02X",
                         ok ? "sent" : "FAIL", f[i].id, f[i].data[0], f[i].data[1],
                         f[i].data[2], f[i].data[3], f[i].data[4], f[i].data[5],
                         f[i].data[6], f[i].data[7]);
            }
            soc = soc >= 900 ? 500 : soc + 10;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
#endif /* CONFIG_BMS_VICTRON_DEMO */

void app_main(void)
{
    board_key_init();

#ifdef CONFIG_BMS_CAN_LOOP_TEST
    can_loop_test();   /* never returns */
    return;
#endif

#ifdef CONFIG_BMS_VICTRON_DEMO
    victron_demo();   /* never returns */
    return;
#endif

#if defined(CONFIG_BMS_REMOTE) && !defined(CONFIG_BMS_RAW_LOGGER)
    /* Remote reporting brings up CAN and the panel itself, only when needed. */
    run_remote();
    return;
#endif

    if (!twai_link_start()) {
        ESP_LOGE(TAG, "CAN did not come up; check the transceiver wiring");
    }

#ifdef CONFIG_BMS_RAW_LOGGER
    raw_logger();
    return;
#else
    lv_display_t *disp = esp32kit_display_init(&board_display_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "display init failed");
        return;
    }

    /*
     * Build the UI before the LVGL task exists, so no lock is needed yet, then
     * hand LVGL over to its own task. From here on every ui_*() call must be
     * inside esp32kit_lvgl_lock() / esp32kit_lvgl_unlock().
     */
    ui_init();

    if (!esp32kit_lvgl_start()) {
        ESP_LOGE(TAG, "LVGL task did not start");
        return;
    }

    system_model_t model;
    poller_t poller;
    bms_model_init(&model);
    poller_init(&poller, &model, poller_default_cfg());

    vbms_t vbms;
    vbms_init(&vbms, VBMS_ENABLED);
    if (vbms.enabled) {
        ESP_LOGI(TAG, "virtual BMS broadcasting Victron 0x355/0x356");
    }

    uint32_t last_ui = 0;
    uint32_t last_health = 0;

    /* The virtual BMS's latest frames, until the poller's next request. */
    can_frame_out_t bcast[VBMS_MAX_FRAMES];
    uint8_t n_bcast = 0;

    /*
     * A key press is latched rather than applied immediately. Taking the LVGL
     * lock can fail while the LVGL task is mid-repaint, and a dropped press
     * would read as a dead button - the one thing the single control on this
     * board must never do. The latch retries every pass until it lands.
     */
    bool input_pending = false;
    bool input_long    = false;

    while (true) {
        const uint32_t now = now_ms();

        /* Drained first: the Victron slot below may reinstall the driver,
         * which empties its receive queue. */
        uint32_t id;
        uint8_t data[8], len;
        while (twai_link_recv(&id, data, &len)) {
            poller_on_frame(&poller, id, data, len, now);
        }

        can_frame_out_t fresh[VBMS_MAX_FRAMES];
        const uint8_t nb = vbms_tick(&vbms, &model, now, fresh);
        if (nb) {
            memcpy(bcast, fresh, sizeof fresh);
            n_bcast = nb;
        }

        can_frame_out_t tx;
        if (poller_tick(&poller, now, &tx)) {
            /* The broadcast waits for the next request: by then the last
             * reply has had its whole gap, so a separate bus can borrow the
             * controller without cutting one off. */
            if (n_bcast) {
                twai_link_send_victron(bcast, n_bcast);
                n_bcast = 0;
            }
            twai_link_send(tx.id, tx.ext, tx.data, tx.len);
        }

        /*
         * The UI is touched only under the lock, and never with an indefinite
         * wait - blocking here would stall the CAN poll loop and make packs
         * look offline. Whatever cannot be done this pass is retried next pass,
         * a couple of milliseconds later.
         */
        bool long_press;
        if (board_key_poll(&long_press)) {
            input_pending = true;
            input_long    = long_press;
        }

        if (input_pending && esp32kit_lvgl_lock(20)) {
            ui_input(input_long ? UI_KEY_LONG : UI_KEY_SHORT);
            ui_update(&model);
            esp32kit_lvgl_unlock();
            input_pending = false;
        }

        /* last_ui only advances once the update actually happened. */
        if (now - last_ui >= UI_UPDATE_MS && esp32kit_lvgl_lock(20)) {
            last_ui = now;
            ui_update(&model);
            esp32kit_lvgl_unlock();
        }

        /*
         * A bus fault leaves the controller silent until it is recovered, and
         * recovery is two steps: bus-off -> stopped -> running. Calling
         * twai_link_recover() on each 2 s tick walks it through both.
         */
        if (now - last_health >= 2000) {
            last_health = now;
            uint32_t tx_failed, rx_missed, bus_errors;
            bool needs_recovery;
            twai_link_stats(&tx_failed, &rx_missed, &bus_errors,
                            &needs_recovery);
            if (needs_recovery) {
                twai_link_recover();
            } else if (bus_errors) {
                ESP_LOGW(TAG, "bus errors %" PRIu32 " tx_failed %" PRIu32
                              " rx_missed %" PRIu32,
                         bus_errors, tx_failed, rx_missed);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }
#endif
}
