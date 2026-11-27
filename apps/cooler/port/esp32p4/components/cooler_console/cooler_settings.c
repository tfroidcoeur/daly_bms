#include "cooler_settings.h"

#include <stdio.h>
#include <stdlib.h>

#include "cooler_cfg_text.h"
#include "esp_log.h"
#include "nvs.h"
#include "esp32kit/nvs_kv.h"

static const char *TAG = "cooler_settings";

#define NS  "cooler"
#define KEY "cfg"

/* 18 keys of at most 16 + 1 + 10 + 1 characters, plus the fingerprint line. */
#define TEXT_MAX 640
/* Largest stored text accepted on load; the probe sizes a heap buffer, not the stack. */
#define LOAD_MAX 1024

static cfg_load_result_t s_result;

static void log_skip(const char *line, const char *why, void *ctx)
{
    (void)ctx;
    ESP_LOGW(TAG, "stored config: skipped \"%s\": %s", line, why);
}

static void fail(esp_err_t err, const char *what)
{
    s_result.kind = CFG_LOAD_ERROR;
    snprintf(s_result.reason, sizeof s_result.reason, "%s", esp_err_to_name(err));
    ESP_LOGE(TAG, "stored config: %s failed: %s", what, esp_err_to_name(err));
}

const cfg_load_result_t *cooler_settings_load_result(void)
{
    return &s_result;
}

static void load_text(cooler_cfg_t *cfg)
{
    nvs_kv_t kv;
    esp_err_t err = nvs_kv_open_ro(&kv, NS);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_kv_close(&kv);
        return;                                 /* first boot: nothing stored */
    }
    if (err != ESP_OK) {
        nvs_kv_close(&kv);
        fail(err, "open");
        return;
    }

    size_t len = 0;
    err = nvs_get_str(kv.h, KEY, NULL, &len);   /* length probe, includes the NUL */
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_kv_close(&kv);
        return;
    }
    if (err != ESP_OK) {
        nvs_kv_close(&kv);
        fail(err, "read");                      /* e.g. ESP_ERR_NVS_INVALID_LENGTH */
        return;
    }
    if (len > LOAD_MAX) {
        nvs_kv_close(&kv);
        s_result.kind = CFG_LOAD_ERROR;
        snprintf(s_result.reason, sizeof s_result.reason, "stored text too big (%u)",
                 (unsigned)len);
        ESP_LOGE(TAG, "stored config is %u bytes, over %u", (unsigned)len, LOAD_MAX);
        return;
    }
    char *text = malloc(len + 1);
    if (!text) {
        nvs_kv_close(&kv);
        fail(ESP_ERR_NO_MEM, "alloc");
        return;
    }
    size_t got = len;
    err = nvs_get_str(kv.h, KEY, text, &got);
    nvs_kv_close(&kv);
    if (err != ESP_OK) {
        free(text);
        fail(err, "read");
        return;
    }
    text[len] = '\0';

    s_result = cooler_cfg_text_parse(cfg, text, log_skip, NULL);
    free(text);
}

void cooler_settings_load(cooler_cfg_t *cfg)
{
    cooler_cfg_defaults(cfg);
    s_result = (cfg_load_result_t){ CFG_LOAD_NONE, 0, false, false, {0} };

    load_text(cfg);

    switch (s_result.kind) {
    case CFG_LOAD_OK:
        if (s_result.skipped > 0 || s_result.defaults_changed) {
            ESP_LOGW(TAG, "stored config applied, %u lines skipped%s", s_result.skipped,
                     s_result.defaults_changed ? ", firmware defaults changed since save" : "");
        } else {
            ESP_LOGI(TAG, "stored config applied");
        }
        break;
    case CFG_LOAD_REJECTED:
        ESP_LOGE(TAG, "stored config rejected (%s), using the defaults", s_result.reason);
        break;
    default:
        break;
    }
    cooler_cfg_load_finish(&s_result, cfg);
    if (s_result.defaults_invalid) {
        ESP_LOGE(TAG, "the built-in defaults are invalid: %s", cooler_cfg_validate(cfg));
    }
}

bool cooler_settings_save(const cooler_cfg_t *cfg, void *user)
{
    (void)user;
    char text[TEXT_MAX];
    if (!cooler_cfg_text_format(cfg, text, sizeof text)) {
        ESP_LOGE(TAG, "config text does not fit");
        return false;
    }

    nvs_kv_t kv;
    if (nvs_kv_open(&kv, NS) != ESP_OK) {
        nvs_kv_close(&kv);
        ESP_LOGE(TAG, "cannot open NVS");
        return false;
    }
    esp_err_t err;
    if (text[0] == '\0') {                      /* all defaults, e.g. `cfg reset` */
        err = nvs_kv_erase_key(&kv, KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    } else {
        err = nvs_kv_set_str(&kv, KEY, text);
    }
    if (err == ESP_OK) {
        err = nvs_kv_commit(&kv);
    }
    nvs_kv_close(&kv);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
        return false;
    }
    /* What is stored now is what was just written: a clean result. */
    s_result = (cfg_load_result_t){ text[0] ? CFG_LOAD_OK : CFG_LOAD_NONE, 0, false, false, {0} };
    cooler_cfg_load_finish(&s_result, cfg);
    return true;
}
