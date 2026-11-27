/*
 * ESP32-S3-RLCD-4.2 board definition.
 *
 * Pin numbers come from the Waveshare schematic and the Zephyr board port,
 * which agree. See docs/bms/hardware/esp32-s3-rlcd-4.2.md.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>

#include "driver/gpio.h"
#include "sdkconfig.h"

#include "esp32kit/board_rlcd42.h"
#include "esp32kit/display.h"

/*
 * --- CAN and the external button --------------------------------------------
 *
 * The 2 x 8 expansion header (P1) brings out GPIO0, 1, 2, 3, 17 and 18. GPIO0
 * is the BOOT strap and GPIO18 drives the KEY button, leaving 1, 2, 3 and 17.
 *
 * GPIO3 is nominally the JTAG-select strap, but that function only exists once
 * the JTAG_SEL_ENABLE eFuse is burned, which it is not from the factory. It is
 * used for CAN RX rather than TX so the pin is held at a defined level at boot:
 * the transceiver's R output idles high (recessive).
 *
 * The CM5 dashboard link (CONFIG_LIER_CM5_LINK, UART1) takes the two free
 * header pins: GPIO2 (P1 pin 9) is TX and GPIO1 (P1 pin 7) is RX by default
 * (CONFIG_LIER_CM5_LINK_TX_GPIO / _RX_GPIO). They must not collide with the
 * CAN, button or second-bus pins; cm5_link.c checks at compile time.
 */
#define BOARD_CAN_TX GPIO_NUM_17 /* P1 pin 13 -> transceiver D */
#define BOARD_CAN_RX GPIO_NUM_3  /* P1 pin 11 <- transceiver R */

/*
 * One mechanical push button on the front, between this pin and GND. It works
 * like the KEY: a short press turns the page, a hold opens cell detail, and a
 * press wakes the board from deep sleep. GPIO0 because that is where the
 * harness puts it (GPIO1 was the plan). It is an RTC GPIO, so ext1 wake-up
 * works, but it is the BOOT strap: held at power-up or reset, the chip starts
 * the ROM download mode instead of the firmware.
 */
#define BOARD_BTN_GPIO GPIO_NUM_0 /* P1 pin 5 (BOOT strap), active low, pull-up */

/*
 * The optional second CAN transceiver, for the Victron frames
 * (CONFIG_BMS_VICTRON_SEPARATE_BUS). By default TX is GPIO44 (U0RXD, P1 pin
 * 12) and RX GPIO1 (P1 pin 7). Never GPIO43: the ROM prints its boot log on
 * U0TXD whatever the console setting. A 10k pull-up on the transceiver's D
 * holds the bus recessive while the TX pin floats, at boot and in deep sleep.
 */
#ifdef CONFIG_BMS_VICTRON_SEPARATE_BUS
#define BOARD_VICTRON_TX ((gpio_num_t)CONFIG_BMS_VICTRON_TX_GPIO)
#define BOARD_VICTRON_RX ((gpio_num_t)CONFIG_BMS_VICTRON_RX_GPIO)
#endif

/*
 * The panel and LVGL setup for this board. Pass it to esp32kit_display_init(), then
 * call esp32kit_lvgl_start(). LVGL is not thread-safe: wrap every lv_*() and ui_*()
 * call in esp32kit_lvgl_lock() / esp32kit_lvgl_unlock().
 */
extern const esp32kit_display_cfg_t board_display_cfg;

/* Configure the external button and, when it is not the Rs line, the KEY.
 * Poll them with board_key_poll(). */
void board_key_init(void);

/*
 * Debounced button poll with press-length classification, for both buttons.
 * Returns true once per release, with `long_press` set for holds over 800 ms.
 */
bool board_key_poll(bool *long_press);

/* ---- remote reporting: sleep and wake ---------------------------------- */

#include "remote.h"

/* Why this boot happened, in core/remote.h's terms. */
remote_wake_t board_wake_cause(void);

/*
 * The transceiver's Rs pin (CONFIG_BMS_CAN_RS_GPIO): low = normal, high =
 * standby. Releases any hold left from deep sleep. No-op when not wired.
 */
void board_can_standby(bool standby);

/*
 * Deep sleep until `seconds` pass (UINT32_MAX: no timer), the button is pressed,
 * or the CAN bus goes dominant. Puts the transceiver in standby and holds the
 * panel's pins so the "Zzz" on the glass survives. Does not return.
 */
void board_deep_sleep(uint32_t seconds);

/* Release the pin holds a deep sleep left; call before touching the panel. */
void board_release_holds(void);

#endif /* BOARD_H */
