/*
 * board.c - Waveshare ESP32-P4-WIFI6-Touch-LCD-4C bring-up.
 *
 * What Waveshare's BSP (esp32_p4_wifi6_touch_lcd_xc) does for the 4-inch
 * 720x720 panel, without the BSP: values from
 * docs/cooler/hardware/demo-extract/bsp_esp32_p4_wifi6_touch_lcd_xc.c and
 * bsp_display.h, cross-checked in docs/cooler/hardware/esp32-p4-lcd-4c.md.
 *
 * Differences from the BSP, on purpose:
 *  - two DPI framebuffers, no DMA2D (see lvgl_glue.c for why);
 *  - the touch controller is reset and probed at both GT911 addresses before
 *    the driver is created, because INT is not wired, so nothing straps the
 *    address at reset (the BSP assumes 0x5D);
 *  - the backlight is put under LEDC (dark) first thing at boot, and is only
 *    switched on by the caller once the first frame is in the framebuffer.
 */
#include "board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_lcd_jd9365.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "board";

/* MIPI-DSI PHY supply: on-chip LDO_VO3 -> VDD_MIPI_DPHY, 2.5 V. */
#define DSI_PHY_LDO_CHAN   3
#define DSI_PHY_LDO_MV     2500
#define DSI_LANES          2
#define DSI_LANE_MBPS      1500
#define DPI_CLOCK_MHZ      80

#define TOUCH_I2C_PORT     1
#define TOUCH_I2C_HZ       400000

/* Backlight: LEDC low-speed, timer 1 / channel 1, 5 kHz, 10 bit, as the BSP. */
#define BL_LEDC_MODE       LEDC_LOW_SPEED_MODE
#define BL_LEDC_TIMER      LEDC_TIMER_1
#define BL_LEDC_CHANNEL    LEDC_CHANNEL_1
#define BL_LEDC_HZ         5000
#define BL_LEDC_RES        LEDC_TIMER_10_BIT
#define BL_DUTY_MAX        1023u

static const jd9365_lcd_init_cmd_t s_lcd_init_cmds[] = {
#include "jd9365_init_4c.inc"
};

static bool s_bl_ready;
static board_frame_done_cb_t s_frame_cb;
static void *s_frame_ctx;

/* ---------------------------------------------------------------- outputs */

#if CONFIG_COOLER_PUMP_ACTIVE_LOW
#define PUMP_ON_LEVEL 0u
#else
#define PUMP_ON_LEVEL 1u
#endif
#if CONFIG_COOLER_FAN_ACTIVE_LOW
#define FAN_ON_LEVEL 0u
#else
#define FAN_ON_LEVEL 1u
#endif

#define PIN_DIFF(a, b) _Static_assert((a) != (b), #a " and " #b " share a GPIO")
PIN_DIFF(CONFIG_COOLER_PUMP_GPIO, CONFIG_COOLER_FAN_GPIO);
PIN_DIFF(CONFIG_COOLER_PUMP_GPIO, CONFIG_COOLER_CAN_TX_GPIO);
PIN_DIFF(CONFIG_COOLER_PUMP_GPIO, CONFIG_COOLER_CAN_RX_GPIO);
PIN_DIFF(CONFIG_COOLER_PUMP_GPIO, CONFIG_COOLER_BACKLIGHT_GPIO);
PIN_DIFF(CONFIG_COOLER_FAN_GPIO, CONFIG_COOLER_CAN_TX_GPIO);
PIN_DIFF(CONFIG_COOLER_FAN_GPIO, CONFIG_COOLER_CAN_RX_GPIO);
PIN_DIFF(CONFIG_COOLER_FAN_GPIO, CONFIG_COOLER_BACKLIGHT_GPIO);
PIN_DIFF(CONFIG_COOLER_CAN_TX_GPIO, CONFIG_COOLER_CAN_RX_GPIO);
PIN_DIFF(CONFIG_COOLER_CAN_TX_GPIO, CONFIG_COOLER_BACKLIGHT_GPIO);
PIN_DIFF(CONFIG_COOLER_CAN_RX_GPIO, CONFIG_COOLER_BACKLIGHT_GPIO);
/* ... and none of them on a display / touch pin. */
#define PIN_NOT_BOARD(p) \
    PIN_DIFF(p, CONFIG_COOLER_LCD_RST_GPIO); PIN_DIFF(p, CONFIG_COOLER_TOUCH_RST_GPIO); \
    PIN_DIFF(p, CONFIG_COOLER_I2C_SDA_GPIO); PIN_DIFF(p, CONFIG_COOLER_I2C_SCL_GPIO)
PIN_NOT_BOARD(CONFIG_COOLER_PUMP_GPIO);
PIN_NOT_BOARD(CONFIG_COOLER_FAN_GPIO);
PIN_NOT_BOARD(CONFIG_COOLER_CAN_TX_GPIO);
PIN_NOT_BOARD(CONFIG_COOLER_CAN_RX_GPIO);
#undef PIN_NOT_BOARD
#undef PIN_DIFF

static const struct {
    gpio_num_t  pin;
    uint32_t    on_level;
    const char *name;
} s_out[2] = {
    [BOARD_OUT_PUMP] = { (gpio_num_t)CONFIG_COOLER_PUMP_GPIO, PUMP_ON_LEVEL, "pump" },
    [BOARD_OUT_FAN]  = { (gpio_num_t)CONFIG_COOLER_FAN_GPIO,  FAN_ON_LEVEL,  "fan" },
};

esp_err_t board_outputs_init(void)
{
    esp_err_t ret = ESP_OK;
    for (size_t i = 0; i < 2; i++) {
        /* Output latch first, direction second: from here on the pin is
         * driven OFF and never pulses ON. Before this (reset, ROM boot) it is
         * high-Z: only an external pull to the inactive level (pull-down for
         * active high, pull-up for active low) keeps it OFF then. */
        const uint32_t off_level = 1u - s_out[i].on_level;
        esp_err_t err = gpio_set_level(s_out[i].pin, off_level);
        if (err == ESP_OK) {
            const gpio_config_t io = {
                .pin_bit_mask = 1ULL << s_out[i].pin,
                .mode = GPIO_MODE_OUTPUT,
                .pull_up_en = GPIO_PULLUP_DISABLE,
                .pull_down_en = GPIO_PULLDOWN_DISABLE,
                .intr_type = GPIO_INTR_DISABLE,
            };
            err = gpio_config(&io);
        }
        if (err == ESP_OK) {
            err = gpio_set_level(s_out[i].pin, off_level);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "%s output GPIO%d: %s", s_out[i].name, (int)s_out[i].pin,
                     esp_err_to_name(err));
            ret = err;
        } else {
            ESP_LOGI(TAG, "%s output GPIO%d OFF (active %s)", s_out[i].name, (int)s_out[i].pin,
                     s_out[i].on_level ? "high" : "low");
        }
    }
    return ret;
}

void board_output_set(board_out_t which, bool on)
{
    if ((unsigned)which >= 2u) {
        return;
    }
    gpio_set_level(s_out[which].pin, on ? s_out[which].on_level : 1u - s_out[which].on_level);
}

/* ---------------------------------------------------------------- backlight */

/*
 * LCD_BL_PWM feeds the boost driver's FB node, so pin LOW = bright. The
 * inversion lives in the LEDC output (output_invert), so duty is "brightness"
 * and duty 0 means the pin sits HIGH = dark. The pin is never configured as a
 * plain GPIO output.
 */
esp_err_t board_backlight_init(void)
{
    if (s_bl_ready) {
        return ESP_OK;   /* already dark and owned by LEDC; do not glitch it */
    }
    const ledc_timer_config_t timer = {
        .speed_mode = BL_LEDC_MODE,
        .duty_resolution = BL_LEDC_RES,
        .timer_num = BL_LEDC_TIMER,
        .freq_hz = BL_LEDC_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");

    const ledc_channel_config_t ch = {
        .gpio_num = CONFIG_COOLER_BACKLIGHT_GPIO,
        .speed_mode = BL_LEDC_MODE,
        .channel = BL_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BL_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
        .flags = { .output_invert = 1 },
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch), TAG, "backlight channel");
    s_bl_ready = true;
    return ESP_OK;
}

void board_backlight_set(int pct)
{
    if (!s_bl_ready) {
        return;
    }
    if (pct < 0) {
        pct = 0;
    } else if (pct > 100) {
        pct = 100;
    }
    const uint32_t duty = BL_DUTY_MAX * (uint32_t)pct / 100u;
    ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, duty);
    ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
    ESP_LOGI(TAG, "backlight %d%%", pct);
}

/* ---------------------------------------------------------------- display */

static esp_err_t display_init(board_t *b)
{
    static esp_ldo_channel_handle_t s_phy_ldo;
    const esp_ldo_channel_config_t ldo = {
        .chan_id = DSI_PHY_LDO_CHAN,
        .voltage_mv = DSI_PHY_LDO_MV,
    };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo, &s_phy_ldo), TAG, "DSI PHY LDO");

    esp_lcd_dsi_bus_handle_t bus = NULL;
    const esp_lcd_dsi_bus_config_t bus_cfg = {
        .bus_id = 0,
        .num_data_lanes = DSI_LANES,
        .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = DSI_LANE_MBPS,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &bus), TAG, "DSI bus");

    esp_lcd_panel_io_handle_t io = NULL;
    const esp_lcd_dbi_io_config_t dbi_cfg = {
        .virtual_channel = 0,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &dbi_cfg, &io), TAG, "DBI io");

    const esp_lcd_dpi_panel_config_t dpi_cfg = {
        .virtual_channel = 0,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = DPI_CLOCK_MHZ,
        .pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565,
        .num_fbs = 2,
        .video_timing = {
            .h_size = BOARD_LCD_H_RES,
            .v_size = BOARD_LCD_V_RES,
            .hsync_back_porch = 20,
            .hsync_pulse_width = 20,
            .hsync_front_porch = 40,
            .vsync_back_porch = 12,
            .vsync_pulse_width = 4,
            .vsync_front_porch = 24,
        },
        .flags.use_dma2d = false,
    };
    const jd9365_vendor_config_t vendor = {
        .init_cmds = s_lcd_init_cmds,
        .init_cmds_size = sizeof s_lcd_init_cmds / sizeof s_lcd_init_cmds[0],
        .mipi_config = {
            .dsi_bus = bus,
            .dpi_config = &dpi_cfg,
            .lane_num = DSI_LANES,
        },
    };
    const esp_lcd_panel_dev_config_t dev_cfg = {
        .bits_per_pixel = 16,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .reset_gpio_num = CONFIG_COOLER_LCD_RST_GPIO,
        .vendor_config = (void *)&vendor,
    };
    /* esp_lcd_jd9365 2.x returns the DPI panel itself (it patches the DPI
     * panel's ops), so DPI calls such as get_frame_buffer work on it. */
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_jd9365(io, &dev_cfg, &b->panel), TAG, "JD9365");
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(b->panel, 2, &b->fb[0], &b->fb[1]),
                        TAG, "framebuffers");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(b->panel), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(b->panel), TAG, "panel init");
    ESP_LOGI(TAG, "display %dx%d RGB565, %d lanes @ %d Mbit/s, DPI %d MHz, fb %p %p",
             BOARD_LCD_H_RES, BOARD_LCD_V_RES, DSI_LANES, DSI_LANE_MBPS, DPI_CLOCK_MHZ,
             b->fb[0], b->fb[1]);
    return ESP_OK;
}

static IRAM_ATTR bool on_frame_buf_complete(esp_lcd_panel_handle_t panel,
                                  esp_lcd_dpi_panel_event_data_t *edata, void *user_ctx)
{
    (void)panel;
    (void)edata;
    (void)user_ctx;
    return s_frame_cb ? s_frame_cb(s_frame_ctx) : false;
}

esp_err_t board_set_frame_done_cb(board_t *b, board_frame_done_cb_t cb, void *user_ctx)
{
    s_frame_cb = cb;
    s_frame_ctx = user_ctx;
    const esp_lcd_dpi_panel_event_callbacks_t cbs = {
        .on_frame_buf_complete = on_frame_buf_complete,
    };
    return esp_lcd_dpi_panel_register_event_callbacks(b->panel, &cbs, NULL);
}

/* ---------------------------------------------------------------- touch */

static esp_err_t touch_init(board_t *b)
{
    i2c_master_bus_handle_t i2c = NULL;
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = TOUCH_I2C_PORT,
        .sda_io_num = CONFIG_COOLER_I2C_SDA_GPIO,
        .scl_io_num = CONFIG_COOLER_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &i2c), TAG, "I2C bus");

    /* Reset the GT911 ourselves first so it is awake for the probe. INT is not
     * wired, so whatever it floats to at the rising edge of RST picks the
     * address (low: 0x5D, high: 0x14); the driver repeats the same reset, so
     * the address found here holds. */
    const gpio_config_t rst = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << CONFIG_COOLER_TOUCH_RST_GPIO,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&rst), TAG, "touch RST");
    gpio_set_level(CONFIG_COOLER_TOUCH_RST_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(CONFIG_COOLER_TOUCH_RST_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    static const uint16_t addrs[] = {
        ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP,
    };
    int found = -1;
    for (size_t i = 0; i < sizeof addrs / sizeof addrs[0]; i++) {
        const esp_err_t r = i2c_master_probe(i2c, addrs[i], 50);
        ESP_LOGI(TAG, "GT911 probe 0x%02X: %s", addrs[i], r == ESP_OK ? "ACK" : esp_err_to_name(r));
        if (r == ESP_OK && found < 0) {
            found = (int)addrs[i];
        }
    }
    if (found < 0) {
        ESP_LOGE(TAG, "GT911 answers at neither 0x5D nor 0x14");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "GT911 at 0x%02X", found);

    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io_cfg.dev_addr = (uint32_t)found;
    io_cfg.scl_speed_hz = TOUCH_I2C_HZ;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(i2c, &io_cfg, &io), TAG, "touch io");

    /* static: the driver keeps the driver_data pointer in its config copy */
    static esp_lcd_touch_io_gt911_config_t gt_cfg;
    gt_cfg.dev_addr = (uint8_t)found;
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = BOARD_LCD_H_RES,
        .y_max = BOARD_LCD_V_RES,
        .rst_gpio_num = CONFIG_COOLER_TOUCH_RST_GPIO,
        .int_gpio_num = GPIO_NUM_NC,
        .levels = { .reset = 0, .interrupt = 0 },
        .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
        .driver_data = &gt_cfg,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_gt911(io, &tp_cfg, &b->touch), TAG, "GT911");
    return ESP_OK;
}

/* ---------------------------------------------------------------- init */

esp_err_t board_init(board_t *b)
{
    *b = (board_t){ 0 };
    /* Normally already done first thing in app_main; then this is a no-op. */
    ESP_RETURN_ON_ERROR(board_backlight_init(), TAG, "backlight");
    ESP_RETURN_ON_ERROR(display_init(b), TAG, "display");
    if (touch_init(b) != ESP_OK) {
        b->touch = NULL;
        ESP_LOGE(TAG, "touch unavailable; display only, taps are ignored");
    }
    return ESP_OK;
}
