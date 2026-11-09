/*
 * Small helpers over one NVS namespace.
 *
 * Getters return the stored value, or `def` when the key is missing or cannot
 * be read (wrong type, too long, namespace not open), so a first boot and a
 * damaged entry both fall back to the build default.
 */
#ifndef NVS_KV_H
#define NVS_KV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "nvs.h"

typedef struct {
    nvs_handle_t h;
    bool         open;
} nvs_kv_t;

/*
 * nvs_flash_init(), erasing and retrying once when the partition is full or
 * was written by a newer NVS version.
 */
esp_err_t nvs_kv_init(void);

/* Read-write. On failure `kv` is still safe to use: getters return defaults
 * and setters fail. */
esp_err_t nvs_kv_open(nvs_kv_t *kv, const char *ns);
/* Read-only: never creates the namespace (ESP_ERR_NVS_NOT_FOUND if it does not
 * exist yet), and setters fail. */
esp_err_t nvs_kv_open_ro(nvs_kv_t *kv, const char *ns);
void      nvs_kv_close(nvs_kv_t *kv);

uint8_t  nvs_kv_get_u8(nvs_kv_t *kv, const char *key, uint8_t def);
uint16_t nvs_kv_get_u16(nvs_kv_t *kv, const char *key, uint16_t def);
uint32_t nvs_kv_get_u32(nvs_kv_t *kv, const char *key, uint32_t def);
int32_t  nvs_kv_get_i32(nvs_kv_t *kv, const char *key, int32_t def);

/* Copies the value, or `def` cut to fit, into `dst` (always terminated).
 * True when the stored value was used. */
bool nvs_kv_get_str(nvs_kv_t *kv, const char *key, char *dst, size_t cap,
                    const char *def);

/* Fills `dst` only when exactly `len` bytes are stored under `key`; otherwise
 * leaves it as it was (holding the caller's defaults) and returns false. */
bool nvs_kv_get_blob(nvs_kv_t *kv, const char *key, void *dst, size_t len);

esp_err_t nvs_kv_set_u8(nvs_kv_t *kv, const char *key, uint8_t v);
esp_err_t nvs_kv_set_u16(nvs_kv_t *kv, const char *key, uint16_t v);
esp_err_t nvs_kv_set_u32(nvs_kv_t *kv, const char *key, uint32_t v);
esp_err_t nvs_kv_set_i32(nvs_kv_t *kv, const char *key, int32_t v);
esp_err_t nvs_kv_set_str(nvs_kv_t *kv, const char *key, const char *v);
esp_err_t nvs_kv_set_blob(nvs_kv_t *kv, const char *key, const void *v, size_t len);

esp_err_t nvs_kv_commit(nvs_kv_t *kv);

/* One key; ESP_ERR_NVS_NOT_FOUND when it is not stored. Takes effect at nvs_kv_commit(). */
esp_err_t nvs_kv_erase_key(nvs_kv_t *kv, const char *key);

/* Every key in the namespace; takes effect at nvs_kv_commit(). */
esp_err_t nvs_kv_erase_all(nvs_kv_t *kv);

#endif /* NVS_KV_H */
