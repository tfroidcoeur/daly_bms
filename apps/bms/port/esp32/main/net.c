#include "net.h"

#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp32kit/wifi.h"

/* esp_http_client's timeout is per socket operation, so a server trickling one
 * byte at a time could hold the radio on for hours. Each operation gets a
 * short timeout, and the whole request a hard deadline on top. */
#define HTTP_OP_TIMEOUT_MS 5000
#define HTTP_DEADLINE_US   (20 * 1000 * 1000)

static const settings_t *g_settings;
static esp32kit_wifi_cfg_t g_wifi;

void net_init(const settings_t *s)
{
    g_settings = s;
    g_wifi.ssid = s->ssid;
    g_wifi.pass = s->pass;

    /* The HTTP client logs request headers at debug level; keep it and TLS
     * to warnings so the bearer token can never reach the serial log. */
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_WARN);
    esp_log_level_set("esp-tls", ESP_LOG_WARN);
    esp_log_level_set("esp-tls-mbedtls", ESP_LOG_WARN);

    esp32kit_wifi_init(&g_wifi);
}

bool net_up(uint32_t timeout_ms)
{
    return esp32kit_wifi_up(timeout_ms);
}

void net_down(void)
{
    esp32kit_wifi_down();
}

bool net_is_up(void)
{
    return esp32kit_wifi_is_up();
}

bool net_rssi(int *dbm)
{
    return esp32kit_wifi_rssi(dbm);
}

bool net_tried(void)
{
    return esp32kit_wifi_tried();
}

static int request(void *ctx, const char *method, const char *path,
                   const char *body, size_t body_len,
                   char *resp, size_t resp_cap, size_t *resp_len)
{
    (void)ctx;
    *resp_len = 0;

    char url[SETTINGS_URL_MAX + 256];
    char auth[16 + SETTINGS_TOKEN_LEN];
    if ((size_t)snprintf(url, sizeof url, "%s%s", g_settings->server, path) >= sizeof url) {
        return REMOTE_ERR_TRANSPORT;
    }
    snprintf(auth, sizeof auth, "Bearer %s", g_settings->token);

    const bool post = strcmp(method, "POST") == 0;
    const esp_http_client_config_t cfg = {
        .url                   = url,
        .method                = post ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms            = HTTP_OP_TIMEOUT_MS,
        .crt_bundle_attach     = esp_crt_bundle_attach,   /* verify the server */
        .disable_auto_redirect = true,                    /* a 3xx is an error */
        .keep_alive_enable     = false,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (h == NULL) {
        return REMOTE_ERR_TRANSPORT;
    }
    esp_http_client_set_header(h, "Authorization", auth);
    if (post) {
        esp_http_client_set_header(h, "Content-Type", "application/json");
    }

    const int64_t deadline = esp_timer_get_time() + HTTP_DEADLINE_US;
    int status = REMOTE_ERR_TRANSPORT;
    if (esp_http_client_open(h, post ? (int)body_len : 0) == ESP_OK &&
        (!post || esp_http_client_write(h, body, (int)body_len) == (int)body_len) &&
        esp_http_client_fetch_headers(h) >= 0) {
        status = esp_http_client_get_status_code(h);
        /* Read at most resp_cap bytes, then one more to tell "exactly full"
         * from "longer than we accept". */
        while (*resp_len < resp_cap) {
            if (esp_timer_get_time() > deadline) {
                status = REMOTE_ERR_TRANSPORT;
                break;
            }
            const int n = esp_http_client_read(h, resp + *resp_len,
                                               (int)(resp_cap - *resp_len));
            if (n <= 0) {
                break;
            }
            *resp_len += (size_t)n;
        }
        char extra;
        if (status != REMOTE_ERR_TRANSPORT && *resp_len == resp_cap &&
            esp_http_client_read(h, &extra, 1) > 0) {
            status = REMOTE_ERR_TOO_LONG;
        }
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    memset(auth, 0, sizeof auth);
    return status;
}

void net_transport(remote_transport_t *t)
{
    t->request = request;
    t->ctx     = NULL;
}
