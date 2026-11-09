#include "cooler_console.h"

#include <stdio.h>
#include <string.h>

#include "esp_console.h"
#include "cooler_settings.h"
#include "esp_log.h"

static const char *TAG = "cooler_console";

static const cmd_t *g_tbl;
static size_t g_n;
static SemaphoreHandle_t g_lock;

static void print_line(void *user, const char *s)
{
    (void)user;
    fputs(s, stdout);
    fputc('\n', stdout);
}

/* One line, as of boot or the last save: stored cfg: ok | none | rejected (...) | nvs error (...), N lines skipped. */
static int cmd_stored(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const cfg_load_result_t *r = cooler_settings_load_result();
    char line[160];
    int n;
    switch (r->kind) {
    case CFG_LOAD_OK:       n = snprintf(line, sizeof line, "stored cfg at boot: ok"); break;
    case CFG_LOAD_REJECTED: n = snprintf(line, sizeof line, "stored cfg at boot: rejected (%s)", r->reason); break;
    case CFG_LOAD_ERROR:    n = snprintf(line, sizeof line, "stored cfg at boot: nvs error (%s)", r->reason); break;
    default:
        n = r->reason[0] ? snprintf(line, sizeof line, "stored cfg at boot: none (%s)", r->reason)
                         : snprintf(line, sizeof line, "stored cfg at boot: none");
        break;
    }
    if (n > 0 && (size_t)n < sizeof line && r->skipped) {
        n += snprintf(line + n, sizeof line - (size_t)n, ", %u lines skipped", r->skipped);
    }
    if (n > 0 && (size_t)n < sizeof line && r->defaults_changed) {
        snprintf(line + n, sizeof line - (size_t)n,
                 " (firmware defaults changed since save)");
    }
    if (n > 0 && (size_t)n < sizeof line && r->defaults_invalid) {
        snprintf(line + n, sizeof line - (size_t)n, " [built-in defaults invalid]");
    }
    print_line(NULL, line);
    return 0;
}

/* cmd_fn_t has no context, so one wrapper serves every entry: find the entry by
 * argv[0] and run it under the lock shared with the main loop. A command that
 * persists (cfg set/reset) therefore holds the lock across the NVS commit, which
 * may stall cooler_tick for tens of ms; this is accepted. */
static int run_locked(int argc, char **argv)
{
    if (argc < 1) {
        return 1;
    }
    for (size_t i = 0; i < g_n; i++) {
        if (strcmp(g_tbl[i].name, argv[0]) == 0) {
            xSemaphoreTake(g_lock, portMAX_DELAY);
            const int r = g_tbl[i].fn(argc, argv);
            if (strcmp(argv[0], "status") == 0) {
                const cfg_load_result_t *l = cooler_settings_load_result();
                const bool clean = (l->kind == CFG_LOAD_OK || l->kind == CFG_LOAD_NONE) &&
                                   l->skipped == 0 && !l->defaults_changed &&
                                   !l->defaults_invalid;
                if (!clean) {
                    print_line(NULL, "stored cfg: not clean, see 'stored'");
                }
            }
            xSemaphoreGive(g_lock);
            return r;
        }
    }
    return 1;
}

void cooler_console_start(cooler_cmd_ctx_t *ctx, SemaphoreHandle_t lock)
{
    ctx->print = print_line;
    g_lock = lock;
    g_tbl = cooler_cmd_bind(ctx, &g_n);

    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "cooler> ";
    esp_console_dev_usb_serial_jtag_config_t dev =
        ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    if (esp_console_new_repl_usb_serial_jtag(&dev, &rc, &repl) != ESP_OK) {
        ESP_LOGE(TAG, "console did not start");
        return;
    }

    for (size_t i = 0; i < g_n; i++) {
        const esp_console_cmd_t c = {
            .command = g_tbl[i].name,
            .help = g_tbl[i].help,
            .func = run_locked,
        };
        if (esp_console_cmd_register(&c) != ESP_OK) {
            ESP_LOGE(TAG, "cannot register %s", g_tbl[i].name);
        }
    }
    const esp_console_cmd_t stored = {
        .command = "stored",
        .help = "show how the stored config was loaded at boot (updated by a later save)",
        .func = cmd_stored,
    };
    if (esp_console_cmd_register(&stored) != ESP_OK) {
        ESP_LOGE(TAG, "cannot register stored");
    }
    esp_console_register_help_command();
    esp_console_start_repl(repl);
}
