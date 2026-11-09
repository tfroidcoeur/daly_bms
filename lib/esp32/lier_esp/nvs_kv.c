#include "nvs_kv.h"

#include <string.h>

#include "nvs_flash.h"

esp_err_t nvs_kv_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* A partition from another firmware: start it over rather than run
         * without settings. */
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    return err;
}

static esp_err_t open_mode(nvs_kv_t *kv, const char *ns, nvs_open_mode_t mode)
{
    const esp_err_t err = nvs_open(ns, mode, &kv->h);
    kv->open = err == ESP_OK;
    if (!kv->open) {
        kv->h = 0;
    }
    return err;
}

esp_err_t nvs_kv_open(nvs_kv_t *kv, const char *ns)
{
    return open_mode(kv, ns, NVS_READWRITE);
}

esp_err_t nvs_kv_open_ro(nvs_kv_t *kv, const char *ns)
{
    return open_mode(kv, ns, NVS_READONLY);
}

void nvs_kv_close(nvs_kv_t *kv)
{
    if (kv->open) {
        nvs_close(kv->h);
    }
    kv->open = false;
    kv->h    = 0;
}

uint8_t nvs_kv_get_u8(nvs_kv_t *kv, const char *key, uint8_t def)
{
    uint8_t v;
    return kv->open && nvs_get_u8(kv->h, key, &v) == ESP_OK ? v : def;
}

uint16_t nvs_kv_get_u16(nvs_kv_t *kv, const char *key, uint16_t def)
{
    uint16_t v;
    return kv->open && nvs_get_u16(kv->h, key, &v) == ESP_OK ? v : def;
}

uint32_t nvs_kv_get_u32(nvs_kv_t *kv, const char *key, uint32_t def)
{
    uint32_t v;
    return kv->open && nvs_get_u32(kv->h, key, &v) == ESP_OK ? v : def;
}

int32_t nvs_kv_get_i32(nvs_kv_t *kv, const char *key, int32_t def)
{
    int32_t v;
    return kv->open && nvs_get_i32(kv->h, key, &v) == ESP_OK ? v : def;
}

bool nvs_kv_get_str(nvs_kv_t *kv, const char *key, char *dst, size_t cap,
                    const char *def)
{
    size_t len = cap;
    if (kv->open && nvs_get_str(kv->h, key, dst, &len) == ESP_OK) {
        return true;
    }
    strncpy(dst, def, cap - 1);
    dst[cap - 1] = '\0';
    return false;
}

bool nvs_kv_get_blob(nvs_kv_t *kv, const char *key, void *dst, size_t len)
{
    size_t stored = 0;
    if (!kv->open || nvs_get_blob(kv->h, key, NULL, &stored) != ESP_OK ||
        stored != len) {
        return false;
    }
    return nvs_get_blob(kv->h, key, dst, &stored) == ESP_OK;
}

esp_err_t nvs_kv_set_u8(nvs_kv_t *kv, const char *key, uint8_t v)
{
    return kv->open ? nvs_set_u8(kv->h, key, v) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_set_u16(nvs_kv_t *kv, const char *key, uint16_t v)
{
    return kv->open ? nvs_set_u16(kv->h, key, v) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_set_u32(nvs_kv_t *kv, const char *key, uint32_t v)
{
    return kv->open ? nvs_set_u32(kv->h, key, v) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_set_i32(nvs_kv_t *kv, const char *key, int32_t v)
{
    return kv->open ? nvs_set_i32(kv->h, key, v) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_set_str(nvs_kv_t *kv, const char *key, const char *v)
{
    return kv->open ? nvs_set_str(kv->h, key, v) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_set_blob(nvs_kv_t *kv, const char *key, const void *v, size_t len)
{
    return kv->open ? nvs_set_blob(kv->h, key, v, len) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_commit(nvs_kv_t *kv)
{
    return kv->open ? nvs_commit(kv->h) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_erase_key(nvs_kv_t *kv, const char *key)
{
    return kv->open ? nvs_erase_key(kv->h, key) : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_kv_erase_all(nvs_kv_t *kv)
{
    return kv->open ? nvs_erase_all(kv->h) : ESP_ERR_NVS_INVALID_HANDLE;
}
