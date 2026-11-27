#include "console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_console.h"
#include "esp32kit/console.h"

#define CLOSED_MSG "console closed - reset, then press the button within 10 s to reopen it"

static settings_t *g_s;
static volatile bool g_checkin;
static bool g_network;

bool console_is_open(void)
{
    return esp32kit_console_is_open();
}

void console_set_network(bool running)
{
    g_network = running;
}

bool console_take_checkin_request(void)
{
    const bool r = g_checkin;
    g_checkin = false;
    return r;
}

static bool closed(void)
{
    if (!console_is_open()) {
        printf(CLOSED_MSG "\n");
        return true;
    }
    return false;
}

static int cmd_server(int argc, char **argv)
{
    if (closed()) return 1;
    if (argc != 2 || !settings_set_server(g_s, argv[1])) {
        printf("usage: server https://host/wp-json/avia-bms/v1\n");
        return 1;
    }
    printf("server saved - reset the board to use it\n");
    return 0;
}

static int cmd_token(int argc, char **argv)
{
    esp32kit_console_scrub_history();
    if (closed()) return 1;
    if (argc != 2 || !settings_set_token(g_s, argv[1])) {
        printf("usage: token <64 lowercase hex characters, from WP admin>\n");
        return 1;
    }
    printf("token saved - reset the board to use it\n");
    return 0;
}

static int cmd_min_checkin(int argc, char **argv)
{
    if (closed()) return 1;
    char *end = NULL;
    const unsigned long v = argc == 2 ? strtoul(argv[1], &end, 10) : 0;
    if (argc != 2 || *end != '\0' || !settings_set_min_checkin(g_s, (uint32_t)v)) {
        printf("usage: min_checkin <seconds, 1-1209600>\n");
        return 1;
    }
    printf("min_checkin %lu s (takes effect after the next reset)\n", v);
    return 0;
}

static int cmd_live(int argc, char **argv)
{
    if (closed()) return 1;
    char *end = NULL;
    const unsigned long v = argc == 2 ? strtoul(argv[1], &end, 10) : 0;
    if (argc != 2 || *end != '\0' || !settings_set_live(g_s, (uint32_t)v)) {
        printf("usage: live <seconds, 0 (off) - 3600>\n");
        return 1;
    }
    printf("live %lu s (a value set in WP admin overrides this)\n", v);
    return 0;
}

static int cmd_status(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    /* Secrets are shown as set or not, never their value. */
    printf("wifi        %s (password %s)\n", g_s->ssid[0] ? g_s->ssid : "-",
           g_s->pass[0] ? "set" : "none");
    printf("server      %s\n", g_s->server);
    printf("token       %s\n", g_s->token[0] ? "set" : "NOT SET");
    printf("min_checkin %lu s\n", (unsigned long)g_s->min_checkin_s);
    printf("live        %lu s%s\n", (unsigned long)g_s->live_s,
           g_s->live_s ? "" : " (off)");
    printf("console     %s\n", console_is_open() ? "open" : "closed");
    printf("network     %s\n", g_network ? "running" : "not started (reset after setting wifi and token)");
    return 0;
}

static int cmd_checkin(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (closed()) return 1;
    if (!g_network) {
        printf("no network yet: set wifi and token, then reset the board\n");
        return 1;
    }
    g_checkin = true;
    printf("checking in - watch the log\n");
    return 0;
}

static bool store_wifi(const char *ssid, const char *pass)
{
    return settings_set_wifi(g_s, ssid, pass);
}

static void register_cmds(void)
{
    const esp_console_cmd_t cmds[] = {
        { .command = "server", .help = "server <https URL of the API>", .func = cmd_server },
        { .command = "token", .help = "token <device token from WP admin>", .func = cmd_token },
        { .command = "min_checkin", .help = "min_checkin <s>: refuse shorter intervals",
          .func = cmd_min_checkin },
        { .command = "live", .help = "live <s>: live reports while the screen is on, 0 = off",
          .func = cmd_live },
        { .command = "status", .help = "show settings (secrets as set/not set)",
          .func = cmd_status },
        { .command = "checkin", .help = "check in with the website now", .func = cmd_checkin },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        esp_console_cmd_register(&cmds[i]);
    }
}

void console_start(settings_t *s)
{
    g_s = s;
    const esp32kit_console_cfg_t cfg = {
        .prompt        = "bms> ",
        .window_s      = CONSOLE_WINDOW_S,
        .closed_msg    = CLOSED_MSG,
        .store_wifi    = store_wifi,
        .register_cmds = register_cmds,
    };
    if (!esp32kit_console_start(&cfg)) {
        g_s = NULL;
    }
}
