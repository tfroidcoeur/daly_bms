#include "board.h"

#include <inttypes.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#include "esp_timer.h"
#include "driver/rtc_io.h"
#include "esp32kit/button.h"
#include "esp32kit/mono_pack.h"
#include "ui.h"

/* The UI is landscape, the glass is portrait: the two must be a quarter turn
 * apart or the panel flush would write outside the framebuffer. */
_Static_assert(ESP32KIT_ST7305_W == UI_VER_RES && ESP32KIT_ST7305_H == UI_HOR_RES,
               "panel and UI geometry must differ by a 90 degree rotation");

static const char *TAG = "board";

#define KEY_LONG_PRESS_US   (800 * 1000)
#define KEY_DEBOUNCE_US     (60 * 1000)

/*
 * Which way the landscape image is rotated onto the portrait glass.
 *
 * The panel scans natively as 300 x 400. The UI is 400 x 300, so every pixel is
 * turned a quarter turn on its way out. Which quarter turn depends on how the
 * board ends up mounted, and that cannot be known until there is a board:
 * flip this to 0 at bring-up if the picture comes out upside down.
 */
#define BOARD_ROTATE_CW 1

/* The panel and LVGL setup for this board; see esp32kit/display.h. */
const esp32kit_display_cfg_t board_display_cfg = {
    .spi_host  = BOARD_LCD_SPI_HOST,
    .clk       = BOARD_LCD_CLK,
    .mosi      = BOARD_LCD_MOSI,
    .cs        = BOARD_LCD_CS,
    .dc        = BOARD_LCD_DC,
    .rst       = BOARD_LCD_RST,
    .pclk_hz   = BOARD_LCD_PCLK_HZ,
    .hor_res   = UI_HOR_RES,
    .ver_res   = UI_VER_RES,
    .rotate_cw = BOARD_ROTATE_CW,
};

/* ---- input: an external button, plus the onboard KEY --------------------- */

/* One mechanical button: the pin, plus the pure state machine from lib/. */
typedef struct {
    gpio_num_t gpio;
    button_t   state;
} btn_t;

static btn_t g_btn = { .gpio = BOARD_BTN_GPIO };

#if !(defined(CONFIG_BMS_CAN_RS_GPIO) && CONFIG_BMS_CAN_RS_GPIO == BOARD_KEY_GPIO)
/* GPIO18 is the KEY only while it is not the transceiver's Rs line. */
#define HAVE_KEY 1
static btn_t g_key = { .gpio = BOARD_KEY_GPIO };
#endif

static void btn_init(btn_t *b)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << b->gpio,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    /*
     * Already down at boot: this is the press that woke us. The wake alone
     * brings the screen up, so its release must not also turn a page - the
     * same rule as the first press on a sleeping screen.
     */
    button_init(&b->state, KEY_DEBOUNCE_US, KEY_LONG_PRESS_US,
                gpio_get_level(b->gpio) == 0, esp_timer_get_time());
}

void board_key_init(void)
{
    /* Deep sleep handed the button pin to the RTC mux for the wake-up; take
     * it back so the ordinary GPIO input works. */
    rtc_gpio_deinit(BOARD_BTN_GPIO);
    btn_init(&g_btn);
#ifdef HAVE_KEY
    btn_init(&g_key);
#endif
}

/* Debounced, reported on release so the hold can be timed. */
static bool btn_poll(btn_t *b, int64_t now, bool *long_press)
{
    const bool down = gpio_get_level(b->gpio) == 0;  /* active low */
    return button_update(&b->state, down, now, long_press);
}

bool board_key_poll(bool *long_press)
{
    const int64_t now = esp_timer_get_time();

    if (btn_poll(&g_btn, now, long_press)) {
        return true;
    }
#ifdef HAVE_KEY
    return btn_poll(&g_key, now, long_press);
#else
    return false;
#endif
}

/* ---- remote reporting: sleep and wake ---------------------------------- */

#if defined(CONFIG_BMS_CAN_RS_GPIO) && CONFIG_BMS_CAN_RS_GPIO >= 0
#define RS_GPIO ((gpio_num_t)CONFIG_BMS_CAN_RS_GPIO)
#endif

/* The panel's control pins: held through deep sleep so the controller sees
 * no reset and no stray clock, and keeps what it shows. */
static const gpio_num_t k_panel_pins[] = {
    BOARD_LCD_CLK, BOARD_LCD_MOSI, BOARD_LCD_CS, BOARD_LCD_DC, BOARD_LCD_RST,
};

remote_wake_t board_wake_cause(void)
{
    switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_TIMER: return REMOTE_WAKE_TIMER;
    case ESP_SLEEP_WAKEUP_EXT1:
        /* The button and CAN RX share ext1; the status says which fired. */
        return (esp_sleep_get_ext1_wakeup_status() & (1ULL << BOARD_BTN_GPIO))
                   ? REMOTE_WAKE_TOUCH : REMOTE_WAKE_CAN;
    default:                     return REMOTE_WAKE_BOOT;
    }
}

void board_release_holds(void)
{
    for (size_t i = 0; i < sizeof k_panel_pins / sizeof k_panel_pins[0]; i++) {
        gpio_hold_dis(k_panel_pins[i]);
    }
    gpio_deep_sleep_hold_dis();
}

void board_can_standby(bool standby)
{
#ifdef RS_GPIO
    gpio_hold_dis(RS_GPIO);
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << RS_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&cfg);
    gpio_set_level(RS_GPIO, standby ? 1 : 0);
#else
    (void)standby;
#endif
}

void board_deep_sleep(uint32_t seconds)
{
    /* Transceiver to standby: its receiver still follows the bus, so any
     * frame on it pulls RX low and wakes us. */
    board_can_standby(true);
#ifdef RS_GPIO
    gpio_hold_en(RS_GPIO);
#endif

    for (size_t i = 0; i < sizeof k_panel_pins / sizeof k_panel_pins[0]; i++) {
        gpio_hold_en(k_panel_pins[i]);
    }
    gpio_deep_sleep_hold_en();

    /*
     * RX idles high (recessive); any frame on the bus drives it low. The
     * button pulls its pin low too. The transceiver drives RX, but the button
     * pin floats without its pull-up, which in deep sleep is the RTC one - and
     * that needs the RTC peripherals kept powered.
     *
     * Only the pack bus wakes the board. A second (Victron) transceiver shares
     * the Rs line, so it is in standby too, and the pull-up on its D keeps
     * its bus recessive while the TX pin floats.
     */
    rtc_gpio_pullup_en(BOARD_BTN_GPIO);
    rtc_gpio_pulldown_dis(BOARD_BTN_GPIO);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_sleep_enable_ext1_wakeup_io((1ULL << BOARD_CAN_RX) | (1ULL << BOARD_BTN_GPIO),
                                    ESP_EXT1_WAKEUP_ANY_LOW);

    if (seconds != UINT32_MAX) {
        esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    }
    ESP_LOGI(TAG, "deep sleep %s", seconds == UINT32_MAX ? "until button or bus" : "");
    esp_deep_sleep_start();
}
