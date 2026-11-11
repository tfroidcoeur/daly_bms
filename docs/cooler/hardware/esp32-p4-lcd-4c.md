# Waveshare ESP32-P4-WIFI6-Touch-LCD-4C (SKU 31522) hardware notes

Research for ESP-IDF v5.5 / LVGL 9 firmware. App needs: one CAN bus (TWAI listen-only, external SN65HVD230 at 3.3 V, 2 GPIOs) and two GPIO outputs (pump, fan).

Conventions: **VERIFIED** = read in primary source (code, schematic, datasheet) with source given. **INFERRED** = deduced from verified facts. **UNCONFIRMED** = not found or contradictory; check on hardware before relying on it.

Source tags:
- `WIKI` = https://www.waveshare.com/wiki/ESP32-P4-WIFI6-Touch-LCD-4C
- `SCH` = ESP32-P4-WIFI6-Touch-LCD-XC-Schematic.pdf (page 1 schematic, page 2 PCB silkscreen). Waveshare names it "XC"; it covers both the 3.4C and 4C.
- `DEMO` = ESP32-P4-WIFI6-Touch-LCD-XC-Demo.zip (paths are zip-internal under `ESP-IDF/`). Copies of the key files are in `demo-extract/`.
- `BSP` = `11_esp_brookesia_phone/components/esp32_p4_wifi6_touch_lcd_xc/` inside DEMO (extract: `demo-extract/bsp_*`).
- `DS` = ESP32-P4 datasheet v0.5 (pre-release) as linked from WIKI.
- `REG` = components.espressif.com API, checked 2026-11-09.

URLs are in `datasheets/fetch-datasheets.sh` (PDFs) and in the header of every file in `demo-extract/` (zip).

## 1. Display panel (VERIFIED unless noted)

| Item | Value | Source |
|---|---|---|
| Panel IC | JD9365 | `07_displaypanel_4inch/main/test_esp_lcd_jd9365.c`; BSP calls `esp_lcd_new_panel_jd9365` |
| Resolution / depth | 720x720, 24 bpp in the test app; RGB565 in the LVGL demo (`BSP_LCD_COLOR_FORMAT_RGB565`) | test app; `10_lvgl_demo_v9/sdkconfig` |
| esp_lcd driver component | `espressif/esp_lcd_jd9365`; demo requests `"*"`; registry latest **2.0.2** (REG). The version the demo build actually resolved is UNCONFIRMED (no `dependencies.lock` read). Pin it yourself. | `07_displaypanel_4inch/main/idf_component.yml`, BSP `idf_component.yml`, REG |
| DSI lanes | 2 (`BSP_LCD_MIPI_DSI_LANE_NUM 2`). Connector P1 is a 30-pin FPC wired for D0, D1, CLK only. | BSP `include/bsp/display.h`; SCH p1 |
| Lane bit rate | **1500 Mbit/s** per lane for 720x720 (`BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS`) | BSP `display.h` |
| DPI pixel clock | **80 MHz** (`BSP_LCD_PIXEL_CLOCK_MHZ 80`; test app `dpi_clock_freq_mhz = 80`) | BSP `.h`; test app |
| DPI timings | hsync back porch 20, pulse 20, front porch 40; vsync back porch 12, pulse 4, front porch 24; `use_dma2d = true` | test app (BSP uses the same panel macro) |
| Init sequence | `lcd_init_cmds[]` in `bsp_esp32_p4_wifi6_touch_lcd_xc.c` line ~42 (extract line ~42). `#if CONFIG_BSP_LCD_TYPE_800_800_3_4_INCH` block first, `#else` block = 720x720 4-inch table (extract lines ~261-478). Standalone copy: `lcd_init_cmds[]` at line ~53 of `07_test_esp_lcd_jd9365.c`. The two 4-inch tables have the same 197 command entries (compared by script). The 3.4-inch table differs, so **select the 4-inch one**. | BSP `.c`; test app |
| Panel create call | `bsp_display_new_with_handles()` in BSP `.c` (~line 826): creates DSI bus with the lane bit rate, DBI IO, then `esp_lcd_new_panel_jd9365` | BSP `.c` |
| Reset pin | **GPIO27** (`BSP_LCD_RST`), via R11 0R to panel RESET | BSP `.h`; SCH p1 |
| DSI PHY power | on-chip LDO channel **3**, **2500 mV** (`BSP_MIPI_DSI_PHY_PWR_LDO_CHAN 3`, "LDO_VO3 connected to VDD_MIPI_DPHY"), enabled by `bsp_enable_dsi_phy_power()` (~line 803) via `esp_ldo_acquire_channel` | BSP `display.h`, `.c` |
| Other LDO | channel 4 used for SD card IO power (`sd_pwr_ctrl`) | BSP `.c` |

Note: BSP comment says LCD reset is shared with touch reset, but SCH p1 shows separate nets (GPIO27 to panel via R11, GPIO23 to touch via R62). The schematic is authoritative; the comment is stale (INFERRED).

## 2. Touch and I2C

| Item | Value | Source |
|---|---|---|
| Touch IC | GT911 (Goodix) | BSP `.c` `bsp_touch_new` uses `ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG()`; BSP `idf_component.yml` |
| esp_lcd_touch component | `espressif/esp_lcd_touch_gt911` `^1`; registry latest **1.2.1** (REG). Also needs `espressif/esp_lcd_touch` (pulled transitively). | BSP `idf_component.yml`; REG |
| GT911 I2C address | UNCONFIRMED. Not stated in demo (taken from the component macro, which defaults to 0x5D; the alternative is 0x14). Depends on INT level at reset; INT is not wired to an MCU GPIO here, so the address is set by board strapping. Scan the bus to confirm. | BSP `.c` |
| Touch RST | **GPIO23** (`BSP_LCD_TOUCH_RST`), via R62 0R | BSP `.h`; SCH p1 |
| Touch INT | **not connected to an MCU GPIO** (`BSP_LCD_TOUCH_INT` = NC; net `TP_INT` goes to test point TP2 only). Use polling, no interrupt. | BSP `.h`; SCH p1 |
| I2C bus pins | **SCL GPIO8, SDA GPIO7**; BSP default I2C port 1, 400 kHz. Also on header pins 35 (SCL) and 37 (SDA), connector J6, camera connector. | BSP `.h`, `Kconfig`; WIKI; SCH |

Other I2C devices:

| Device | Address | Source / status |
|---|---|---|
| ES8311 audio codec | WIKI says "18". 7-bit 0x18 is the standard ES8311 address with CE low (INFERRED). | WIKI; address base UNCONFIRMED |
| ES7210 mic ADC | BSP uses `ES7210_CODEC_DEFAULT_ADDR` (value in the component). SCH shows address-strap resistors (R93 marked "0x40", R94 0R). UNCONFIRMED. | BSP `.h`; SCH |
| GT911 | see above | UNCONFIRMED |
| Camera sensor (via CSI connector) and any RTC | not enumerated; UNCONFIRMED | |

None of these conflict with a CAN app: do not use GPIO7/8 for anything else.

## 3. Backlight

| Item | Value | Source |
|---|---|---|
| Pin | **GPIO26** (`BSP_LCD_BACKLIGHT`) | BSP `.h`; SCH p1 |
| Method | LEDC PWM, low-speed mode, timer 1, channel 1 (`CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH`), 5 kHz, 10-bit | BSP `bsp_display_brightness_init` (~line 748) |
| Polarity | **Inverted**: `flags.output_invert = 1`, duty = 1023 * percent / 100. Test app uses `BK_LIGHT_ON_LEVEL 0`. | BSP `.c`; test app |
| Why | GPIO26 -> R65 0R -> `LCD_BL_PWM` -> R37 10K into the FB node of the AP3032KTR-G1 boost LED driver (U2). Pin high = dimmer, low = brighter. So with the pin low or floating at boot the screen is at or near full brightness, and LEDC `output_invert` handles it. | SCH p1 |
| Enable | U2 EN net `BL_EN4` has a 100K pull-up to 3V3 (R57); optional 0R R61 to GPIO33, normally not populated (UNCONFIRMED whether populated). Treat GPIO33 as reserved. | SCH p1 |

Do not run SDK code that drives GPIO26 as a plain active-high output.

## 4. 40-pin header J8 (SCH p1, cross-checked with silkscreen on SCH p2)

Odd pins on the left column, even pins on the right. "Free" means: net appears only on the P4 symbol and J8, no other on-board peripheral found (INFERRED from net-label counts in the schematic; confirm with a continuity check if it matters).

| Pin | Signal | Pin | Signal |
|---|---|---|---|
| 1 | GND | 2 | GPIO30 (free) |
| 3 | GPIO47 (free) | 4 | GPIO46 (free) |
| 5 | GPIO52 (free) | 6 | GPIO31 (free) |
| 7 | GPIO48 (free) | 8 | GND |
| 9 | GPIO32 (free) | 10 | GPIO34 (STRAPPING, JTAG source select) |
| 11 | GPIO51 (free) | 12 | GND |
| 13 | USB1 D- (GPIO24) | 14 | USB1 D+ (GPIO25) |
| 15 | GND | 16 | GPIO49 (free) |
| 17 | GPIO50 (free) | 18 | GPIO36 (STRAPPING) |
| 19 | GPIO2 (free; JTAG pad MTCK) | 20 | GPIO35 (STRAPPING; BOOT button, DTR; R40 4.7K pull-up) |
| 21 | GPIO3 (free; JTAG pad MTDI) | 22 | GND |
| 23 | 3V3 | 24 | GPIO4 (free; JTAG pad MTMS) |
| 25 | GPIO28 (free) | 26 | GPIO5 (free; JTAG pad MTDO) |
| 27 | GPIO20 (free) | 28 | GND |
| 29 | GPIO21 (free) | 30 | GPIO22 (free) |
| 31 | GND | 32 | GPIO38 (UART0 RX, silk RXD; STRAPPING) |
| 33 | GPIO29 (free) | 34 | GPIO37 (UART0 TX, silk TXD; STRAPPING) |
| 35 | I2C SCL (GPIO8) | 36 | GND |
| 37 | I2C SDA (GPIO7) | 38 | 5V |
| 39 | 3V3 | 40 | 5V |

Pins used on the board but not on the header (SCH, WIKI, BSP):

| GPIO | Use |
|---|---|
| 0, 1 | 32.768 kHz RTC crystal (XTAL32K) |
| 6, 54 | ESP32-C6 coprocessor (`C6_IO2`, `C6_CHIP_PU`) via 0R |
| 14-19 | ESP32-C6 SDIO |
| 9-13 | I2S audio (MCLK 13, SCLK 12, ASDOUT 11, LRCK 10, DSDIN 9), per WIKI |
| 23 | touch reset |
| 26, 27, (33) | backlight PWM, LCD reset, optional BL enable |
| 39-44 | SD card (D0-D3 = 39-42, CLK 43, CMD 44) |
| 45 | SD power enable (PMOS gate, R27 10K) - found in SCH, not on WIKI |
| 53 | audio PA control, active high |

Strapping and special notes (DS v0.5): strapping pins are GPIO34-38. GPIO2-5 are the JTAG pads (usable as GPIO if JTAG is not needed; JTAG source is selected by GPIO34). GPIO24/25 are USB1 pads.

## 5. Recommendation

| Function | GPIO | Header pin | Nearby power/GND |
|---|---|---|---|
| CAN TX (to SN65HVD230 D/TXD) | **GPIO28** | 25 | 3V3 pin 23 and GND pin 22 |
| CAN RX (from SN65HVD230 R/RXD) | **GPIO20** | 27 | GND pin 28 |
| Pump output | **GPIO21** | 29 | GND pin 28 / 31 |
| Fan output | **GPIO22** | 30 | GND pin 31 |

Power the transceiver from header pin 23 (3V3), GND pin 22 or 28. Pump/fan loads should be switched by a MOSFET or relay board with its own supply (5V is on pins 38/40).

Why these four:
- None is a strapping pin (GPIO34-38), a JTAG pad (2-5), a USB pad (24/25), UART0 (37/38), I2C (7/8), nor used by display, touch, SD, audio, C6 or backlight (SCH net counts).
- GPIO20/21/22: DS lists no special function and no default pull at or after reset (VERIFIED in v0.5). They sit on VDD_IO_0. GPIO28 is on VDD_IO_4 (a different supply domain, also 3.3 V on this board, INFERRED). All four are in the contiguous run of pins 25 to 30, near GND pins 22, 28, 31.
- If the two supply domains matter to you, swap so all four come from one domain, e.g. CAN on GPIO20/21 (pins 27, 29) and pump/fan on GPIO22 + GPIO28. This is a preference, not a verified requirement.

Boot glitch and pull notes:
- Pins start as high-impedance inputs with no pull listed in DS v0.5; during ROM boot and before your `gpio_config` they float. A floating pump/fan gate can glitch. **Fit a 10K pull-down on each output's gate/driver input** (recommendation, not measured). Configure the output level to 0 before enabling the direction.
- **Decided 2026-11-11: a dead P4 means cooling ON.** Keep the pull-down, but switch the pump and fan through the relay's normally closed contact and set `COOLER_PUMP_ACTIVE_LOW` / `COOLER_FAN_ACTIVE_LOW`: the P4 drives the pin high to turn a load *off*, and anything that leaves the pin undriven (no power, reset, ROM boot) lets it run. See [architecture.md](../../architecture.md#dead-node-cooling-on).
- CAN TX: the SN65HVD230 drives the bus recessive while TXD is high; a floating TXD can look dominant on some boards. In listen-only TWAI the peripheral never transmits, but a 10K pull-up to 3V3 on TXD keeps the transceiver quiet during boot. Tie the transceiver's Rs pin to GND (high-speed mode). Do **not** use Rs high (standby) for listen-only: in standby the SN65HVD230 receiver is a low-speed wake-up path and will not pass 250 kbit/s frames reliably.
- DS v0.5 is a pre-release; its pull/reset statements are not authoritative (see section 8). Measure with a scope on one board before trusting.
- Avoid pins 19/21/24/26 (GPIO2-5) unless you disable JTAG use. They carry weak pull-ups at reset per DS (GPIO2 "IE, WPU"), which would pulse a gate high at boot.

## 6. Memory and sdkconfig

| Item | Value | Source |
|---|---|---|
| Chip / module | ESP32-P4NRW32: 32 MB PSRAM stacked, 32 MB NOR flash | WIKI |
| Flash chip | GD25Q256 (U12) | SCH |
| Flash size setting | demo sets 32MB at the end of `10_lvgl_demo_v9/sdkconfig.defaults` (the file sets 16MB earlier, then overrides) | `demo-extract/10_lvgl_demo_v9.sdkconfig.defaults` |
| Flash mode | QIO (`CONFIG_ESPTOOLPY_FLASHMODE_QIO`) plus `SPI_FLASH_SUPPORT_GD_CHIP` | same |
| Target | `CONFIG_IDF_TARGET="esp32p4"` | same |
| Chip revision | `CONFIG_ESP32P4_REV_MIN_1=y` (REV_MIN_FULL=1) in the generated `sdkconfig`: needs silicon v0.1 or newer (REV_MIN_FULL is major*100+minor, so 1 = v0.1). Board silicon revision itself UNCONFIRMED (read with `esptool chip_id`/boot log). | `10_lvgl_demo_v9/sdkconfig` |
| CPU frequency | `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=360` | same |
| PSRAM | `SPIRAM=y`, `SPIRAM_SPEED_200M` (speed 200), `SPIRAM_XIP_FROM_PSRAM=y` | demo sdkconfig.defaults |
| L2 cache | `CACHE_L2_CACHE_256KB`, `CACHE_L2_CACHE_LINE_128B` | same |
| FreeRTOS | `FREERTOS_HZ=1000`, main task stack 10240 | same |
| LVGL | `LV_OS_FREERTOS`, `LV_DEF_REFR_PERIOD=15`, `LV_DRAW_SW_DRAW_UNIT_CNT=2`, `LV_ATTRIBUTE_FAST_MEM_USE_IRAM`, Montserrat fonts | same |
| Other | `IDF_EXPERIMENTAL_FEATURES=y`, `ESP_TASK_WDT_EN=n` (test app), `COMPILER_OPTIMIZATION_PERF=y` | same, test app |
| BSP options | `BSP_LCD_DPI_BUFFER_NUMS` 1 (LVGL demo) or 2 (Brookesia), `BSP_DISPLAY_LVGL_AVOID_TEAR=y`, `BSP_DISPLAY_LVGL_DIRECT_MODE=y` (Brookesia) | `11_brookesia.sdkconfig.defaults` |
| ESP-IDF version | demo headers say 5.4.0 (LVGL demo) and 5.5.0 (Brookesia); BSP needs IDF >= 5.3 | file headers, BSP `idf_component.yml` |

Note: the shipped LVGL demo `sdkconfig` defaults to the **3.4-inch 800x800** panel (`BSP_LCD_TYPE_800_800_3_4_INCH=y`). For this 4C board set `CONFIG_BSP_LCD_TYPE_720_720_4_INCH=y` (Kconfig choice `BSP_LCD_TYPE`).

## 7. LVGL integration in the demo

| Item | Value | Source |
|---|---|---|
| esp_lvgl_port | yes, `espressif/esp_lvgl_port ^2` (registry latest 2.9.0, REG). `bsp_display_start_with_config()` with `ESP_LVGL_PORT_INIT_CONFIG()`, `lvgl_port_add_disp_dsi` with `avoid_tearing` option | BSP `.c`, `10_lvgl_demo_v9/main/main.c` |
| LVGL version | `lvgl/lvgl 9.2.0` pinned in `10_lvgl_demo_v9/main/idf_component.yml`; BSP allows `>=8,<10`. Registry latest is 9.6.0 (REG). Another demo (`09_lvgl_demo_v8`) uses LVGL 8 (not examined). | demo files; REG |
| PPA | **Not enabled** in the LVGL layer: `# CONFIG_LVGL_PORT_ENABLE_PPA is not set` | `10_lvgl_demo_v9/sdkconfig` |
| 2D-DMA | `flags.use_dma2d = true` in the DPI panel config, both in the test app and in the BSP (line 882 of the extract). | BSP `.c`, test app |
| Draw buffer | demo main sets `.buff_dma = true`; two software draw units | `main.c`, sdkconfig |
| Backlight | demo sets 50% via `bsp_display_brightness_set(50)` | `main.c` |

Registry components for this board: `waveshare/esp32_p4_wifi6_touch_lcd_xc` latest **3.0.1** (REG). The bundled copy in the demo is v0.0.1 (older, but contains the 4-inch table); source repo https://github.com/waveshareteam/Waveshare-ESP32-components, path `bsp/esp32_p4_wifi6_touch_lcd_xc`, commit 212d94cb4107d2a2c507eb409eb116a752590667 (from the bundled `idf_component.yml`). Behaviour of 3.0.1 vs the bundled 0.0.1 was not compared.

## 8. UNCONFIRMED list

1. GT911 I2C address (0x5D or 0x14).
2. ES7210 and ES8311 exact addresses (WIKI says "18" for the codec, base unstated).
3. Resolved versions of `esp_lcd_jd9365` / `esp_lcd_touch_gt911` / `esp_lvgl_port` used when Waveshare built the demo. Only constraints are known (`*`, `^1`, `^2`).
4. Whether R61 (GPIO33 to backlight enable) is populated.
5. "Free" status of header GPIOs is inferred from schematic net-label counts, not from a continuity test.
6. DS v0.5 inconsistency: Table 3-1 lists GPIO36 as floating at reset, a later pin-default listing says "IE, WPU". Pre-release datasheet; do not rely on pull states for GPIO34-38. Pull defaults for GPIO20/21/22/28 are "none listed", which is an absence of data, not a guarantee.
7. DSI PHY lane bit rate inside the `JD9365_PANEL_BUS_DSI_2CH_CONFIG()` macro (the BSP passes 1500 Mbit/s explicitly; the standalone test app takes the macro default, unseen).
8. Board silicon revision (demo requires >= v0.1).
9. Other I2C devices (camera sensor, any RTC).
10. Public JD9365 and GT911 datasheets were not found, so none is fetched.

## 9. Files

- `datasheets/fetch-datasheets.sh` - downloads schematic, ESP32-P4 datasheet and TRM, ES8311 datasheet (PDFs gitignored).
- `demo-extract/` - verbatim extracts from the Waveshare demo zip, each with a header comment giving the zip-internal path and the zip URL.
