/* Cooler configuration: defaults, validation and a table-driven key/value interface. */
#ifndef COOLER_CFG_H
#define COOLER_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Defaults; the build may override any of them with -D (Kconfig feeds these later). */
#ifndef COOLER_DEFAULT_COOL_MAX
#define COOLER_DEFAULT_COOL_MAX 40
#endif
#ifndef COOLER_DEFAULT_HOT_MIN
#define COOLER_DEFAULT_HOT_MIN 70
#endif
#ifndef COOLER_DEFAULT_TOO_HOT_MIN
#define COOLER_DEFAULT_TOO_HOT_MIN 85
#endif
#ifndef COOLER_DEFAULT_PUMP_ON
#define COOLER_DEFAULT_PUMP_ON 50
#endif
#ifndef COOLER_DEFAULT_PUMP_OFF
#define COOLER_DEFAULT_PUMP_OFF 42
#endif
#ifndef COOLER_DEFAULT_FAN_ON
#define COOLER_DEFAULT_FAN_ON 65
#endif
#ifndef COOLER_DEFAULT_FAN_OFF
#define COOLER_DEFAULT_FAN_OFF 55
#endif
#ifndef COOLER_DEFAULT_MIN_VALID
#define COOLER_DEFAULT_MIN_VALID (-40)
#endif
#ifndef COOLER_DEFAULT_MAX_VALID
#define COOLER_DEFAULT_MAX_VALID 240
#endif
#ifndef COOLER_DEFAULT_GAUGE_MAX
#define COOLER_DEFAULT_GAUGE_MAX 120
#endif
#ifndef COOLER_DEFAULT_COB_ID
#define COOLER_DEFAULT_COB_ID 0x281
#endif
#ifndef COOLER_DEFAULT_TEMP_OFFSET
#define COOLER_DEFAULT_TEMP_OFFSET 0
#endif
#ifndef COOLER_DEFAULT_HEATSINK_OFFSET
#define COOLER_DEFAULT_HEATSINK_OFFSET 2
#endif
#ifndef COOLER_DEFAULT_CAN_BITRATE
#define COOLER_DEFAULT_CAN_BITRATE 250000
#endif
#ifndef COOLER_DEFAULT_STALE_MS
#define COOLER_DEFAULT_STALE_MS 2000
#endif
#ifndef COOLER_DEFAULT_BOOT_GRACE_MS
#define COOLER_DEFAULT_BOOT_GRACE_MS 60000
#endif
#ifndef COOLER_DEFAULT_OVERRIDE_MS
#define COOLER_DEFAULT_OVERRIDE_MS 600000
#endif
#ifndef COOLER_DEFAULT_ACK_MS
#define COOLER_DEFAULT_ACK_MS 60000
#endif
#ifndef COOLER_DEFAULT_CLEAR_HOLDOFF_MS
#define COOLER_DEFAULT_CLEAR_HOLDOFF_MS 5000
#endif

typedef struct {
    int16_t  cool_max, hot_min, too_hot_min;
    int16_t  pump_on, pump_off;
    int16_t  fan_on, fan_off;
    int16_t  min_valid, max_valid;
    int16_t  gauge_max;
    uint32_t cob_id;
    int8_t   temp_offset;
    int8_t   heatsink_offset;
    uint32_t can_bitrate;       /* 0 = auto */
    uint32_t stale_ms;
    uint32_t boot_grace_ms;     /* outputs stay OFF this long before the first frame; 0 = none */
    uint32_t override_ms;
    uint32_t ack_ms;
    uint32_t clear_holdoff_ms;
} cooler_cfg_t;

void cooler_cfg_defaults(cooler_cfg_t *cfg);

/* NULL when the whole configuration is consistent, else a human readable reason. */
const char *cooler_cfg_validate(const cooler_cfg_t *c);

/*
 * Set one key from text (decimal or 0x hex; "auto" for can_bitrate). Applied to a
 * copy, the whole copy is validated, and only a valid result is committed.
 * On failure *err (if not NULL) points to a message and cfg is untouched.
 */
bool cooler_cfg_set(cooler_cfg_t *cfg, const char *key, const char *value,
                    const char **err);

/*
 * Set one key from text with the per-key parse and range check only: no
 * cross-field validation, so *cfg may end up inconsistent until the caller runs
 * cooler_cfg_validate. On failure *err (if not NULL) says why and cfg is untouched.
 */
bool cooler_cfg_put(cooler_cfg_t *cfg, const char *key, const char *value,
                    const char **err);

/* Format one key's value into buf. False for an unknown key or a too small buffer. */
bool cooler_cfg_format(const cooler_cfg_t *cfg, const char *key, char *buf, size_t n);

/* Call cb for every key, in table order. */
void cooler_cfg_foreach(const cooler_cfg_t *cfg,
                        void (*cb)(const char *key, const char *val, void *ctx),
                        void *ctx);

#endif /* COOLER_CFG_H */
