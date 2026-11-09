/*
 * Serial console for the cooler: esp_console over USB-Serial-JTAG, serving the
 * command table of cooler_cmd.h.
 *
 * The project's sdkconfig.defaults must set CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y
 * (the P4 default is UART), else esp_console does not declare the USB REPL.
 */
#ifndef COOLER_CONSOLE_H
#define COOLER_CONSOLE_H

#include "cooler_cmd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/*
 * Start the REPL (prompt "cooler> ") and register every command of
 * cooler_cmd_bind(ctx). ctx must stay valid for the life of the program; its
 * print callback is set here to write to stdout.
 *
 * The cooler, its config and the alarm state belong to one task, but the console
 * runs in its own. Every command therefore runs holding `lock` (a mutex made by
 * the caller). The main loop MUST take the same lock around every call into the
 * cooler/alarm state (cooler_tick, cooler_on_sample, cooler_get_status, ...) and
 * every read of the config.
 */
void cooler_console_start(cooler_cmd_ctx_t *ctx, SemaphoreHandle_t lock);

#endif /* COOLER_CONSOLE_H */
