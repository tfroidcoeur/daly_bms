#include "cooler_cfg.h"

#include <stdio.h>
#include <string.h>

typedef enum { K_I16, K_I8, K_U32, K_HEX, K_RATE } key_type_t;

typedef struct {
    const char *name;
    key_type_t  type;
    size_t      offset;
    long long   min, max;
} key_t_;

#define KEY(n, t, lo, hi) { #n, t, offsetof(cooler_cfg_t, n), lo, hi }

/* min/max here are the representable/sane range; cross-field rules are in validate. */
static const key_t_ KEYS[] = {
    KEY(cool_max,         K_I16, -1000, 1000),
    KEY(hot_min,          K_I16, -1000, 1000),
    KEY(too_hot_min,      K_I16, -1000, 1000),
    KEY(pump_on,          K_I16, -1000, 1000),
    KEY(pump_off,         K_I16, -1000, 1000),
    KEY(fan_on,           K_I16, -1000, 1000),
    KEY(fan_off,          K_I16, -1000, 1000),
    KEY(min_valid,        K_I16, -1000, 1000),
    KEY(max_valid,        K_I16, -1000, 1000),
    KEY(gauge_max,        K_I16, -1000, 1000),
    KEY(cob_id,           K_HEX, 0, 0x7FF),
    KEY(temp_offset,      K_I8,  0, 6),
    KEY(heatsink_offset,  K_I8,  -1, 7),
    KEY(can_bitrate,      K_RATE, 0, 1000000),
    KEY(stale_ms,         K_U32, 250, 60000),
    KEY(boot_grace_ms,    K_U32, 0, 600000),
    KEY(override_ms,      K_U32, 1000, 86400000),
    KEY(ack_ms,           K_U32, 1000, 3600000),
    KEY(clear_holdoff_ms, K_U32, 0, 60000),
};
#define NKEYS (sizeof KEYS / sizeof KEYS[0])

static long long get(const cooler_cfg_t *c, const key_t_ *k)
{
    const unsigned char *p = (const unsigned char *)c + k->offset;
    switch (k->type) {
    case K_I16: { int16_t v;  memcpy(&v, p, sizeof v); return v; }
    case K_I8:  { int8_t v;   memcpy(&v, p, sizeof v); return v; }
    default:    { uint32_t v; memcpy(&v, p, sizeof v); return v; }
    }
}

static void store(cooler_cfg_t *c, const key_t_ *k, long long val)
{
    unsigned char *p = (unsigned char *)c + k->offset;
    switch (k->type) {
    /* val was range-checked against the key's min/max, so these narrowing casts never
     * hit the implementation-defined out-of-range conversion. */
    case K_I16: { int16_t v = (int16_t)val;  memcpy(p, &v, sizeof v); break; }
    case K_I8:  { int8_t v = (int8_t)val;    memcpy(p, &v, sizeof v); break; }
    default:    { uint32_t v = (uint32_t)val; memcpy(p, &v, sizeof v); break; }
    }
}

static const key_t_ *find(const char *name)
{
    if (!name) {
        return NULL;
    }
    for (size_t i = 0; i < NKEYS; i++) {
        if (strcmp(KEYS[i].name, name) == 0) {
            return &KEYS[i];
        }
    }
    return NULL;
}

void cooler_cfg_defaults(cooler_cfg_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->cool_max = COOLER_DEFAULT_COOL_MAX;
    cfg->hot_min = COOLER_DEFAULT_HOT_MIN;
    cfg->too_hot_min = COOLER_DEFAULT_TOO_HOT_MIN;
    cfg->pump_on = COOLER_DEFAULT_PUMP_ON;
    cfg->pump_off = COOLER_DEFAULT_PUMP_OFF;
    cfg->fan_on = COOLER_DEFAULT_FAN_ON;
    cfg->fan_off = COOLER_DEFAULT_FAN_OFF;
    cfg->min_valid = COOLER_DEFAULT_MIN_VALID;
    cfg->max_valid = COOLER_DEFAULT_MAX_VALID;
    cfg->gauge_max = COOLER_DEFAULT_GAUGE_MAX;
    cfg->cob_id = COOLER_DEFAULT_COB_ID;
    cfg->temp_offset = COOLER_DEFAULT_TEMP_OFFSET;
    cfg->heatsink_offset = COOLER_DEFAULT_HEATSINK_OFFSET;
    cfg->can_bitrate = COOLER_DEFAULT_CAN_BITRATE;
    cfg->stale_ms = COOLER_DEFAULT_STALE_MS;
    cfg->boot_grace_ms = COOLER_DEFAULT_BOOT_GRACE_MS;
    cfg->override_ms = COOLER_DEFAULT_OVERRIDE_MS;
    cfg->ack_ms = COOLER_DEFAULT_ACK_MS;
    cfg->clear_holdoff_ms = COOLER_DEFAULT_CLEAR_HOLDOFF_MS;
}

const char *cooler_cfg_validate(const cooler_cfg_t *c)
{
    for (size_t i = 0; i < NKEYS; i++) {
        const long long v = get(c, &KEYS[i]);
        if (v < KEYS[i].min || v > KEYS[i].max) {
            return "a value is out of its allowed range";
        }
    }
    if (!(c->cool_max < c->hot_min && c->hot_min < c->too_hot_min)) {
        return "bands must satisfy cool_max < hot_min < too_hot_min";
    }
    if (c->gauge_max <= 0 || c->gauge_max > 250) {
        return "gauge_max must be in 1..250";
    }
    if (c->too_hot_min > c->gauge_max) {
        return "too_hot_min must not exceed gauge_max";
    }
    /* At or above too_hot_min the outputs are forced ON anyway; a threshold beyond it
     * (or a max_valid below it) would make normal cooling control unreachable. */
    if (c->pump_on > c->too_hot_min) {
        return "pump_on must be <= too_hot_min";
    }
    if (c->fan_on > c->too_hot_min) {
        return "fan_on must be <= too_hot_min";
    }
    if (c->too_hot_min > c->max_valid) {
        return "too_hot_min must be <= max_valid";
    }
    if (!(c->pump_off < c->pump_on)) {
        return "pump_off must be below pump_on";
    }
    if (!(c->fan_off < c->fan_on)) {
        return "fan_off must be below fan_on";
    }
    if (!(c->min_valid < c->max_valid)) {
        return "min_valid must be below max_valid";
    }
    if (!(c->min_valid > -50)) {
        return "min_valid must be above -50 (the sensor fault value)";
    }
    if (!(c->max_valid < 250)) {
        return "max_valid must be below 250 (the sensor fault value)";
    }
    if (c->cob_id > 0x7FF) {
        return "cob_id must be an 11-bit identifier (<= 0x7FF)";
    }
    switch (c->can_bitrate) {
    case 0: case 125000: case 250000: case 500000: case 1000000:
        break;
    default:
        return "can_bitrate must be auto, 125000, 250000, 500000 or 1000000";
    }
    if (c->stale_ms < 250 || c->stale_ms > 60000) {
        return "stale_ms must be in 250..60000";
    }
    if (c->boot_grace_ms > 600000) {
        return "boot_grace_ms must be in 0..600000";
    }
    if (c->temp_offset < 0 || c->temp_offset > 6) {
        return "temp_offset must leave room for 2 bytes in an 8 byte frame (0..6)";
    }
    if (c->heatsink_offset < -1 || c->heatsink_offset > 7) {
        return "heatsink_offset must be -1 (absent) or 0..7";
    }
    return NULL;
}

/* Decimal or 0x hex, optional leading '-'. Whole string must be consumed. */
static bool parse_num(const char *s, long long *out)
{
    bool neg = false;
    unsigned base = 10;
    if (*s == '-') {
        neg = true;
        s++;
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    if (!*s) {
        return false;
    }
    long long v = 0;
    for (; *s; s++) {
        unsigned d;
        if (*s >= '0' && *s <= '9') {
            d = (unsigned)(*s - '0');
        } else if (base == 16 && *s >= 'a' && *s <= 'f') {
            d = (unsigned)(*s - 'a') + 10;
        } else if (base == 16 && *s >= 'A' && *s <= 'F') {
            d = (unsigned)(*s - 'A') + 10;
        } else {
            return false;
        }
        v = v * base + d;
        if (v > 0xFFFFFFFFFFLL) {       /* far beyond any key's range; avoids overflow */
            return false;
        }
    }
    *out = neg ? -v : v;
    return true;
}

bool cooler_cfg_put(cooler_cfg_t *cfg, const char *key, const char *value,
                    const char **err)
{
    const char *msg = NULL;
    const key_t_ *k = find(key);
    long long v = 0;

    if (!k) {
        msg = "unknown key";
    } else if (!value) {
        msg = "missing value";
    } else if (k->type == K_RATE && strcmp(value, "auto") == 0) {
        v = 0;
    } else if (!parse_num(value, &v)) {
        msg = "not a number";
    } else if (v < k->min || v > k->max) {
        msg = "value out of range";
    }

    if (msg) {
        if (err) {
            *err = msg;
        }
        return false;
    }
    store(cfg, k, v);
    return true;
}

bool cooler_cfg_set(cooler_cfg_t *cfg, const char *key, const char *value,
                    const char **err)
{
    cooler_cfg_t copy = *cfg;
    const char *msg = NULL;
    if (cooler_cfg_put(&copy, key, value, &msg)) {
        msg = cooler_cfg_validate(&copy);
        if (!msg) {
            *cfg = copy;
            return true;
        }
    }
    if (err) {
        *err = msg;
    }
    return false;
}

static bool fmt_key(const cooler_cfg_t *cfg, const key_t_ *k, char *buf, size_t n)
{
    const long long v = get(cfg, k);
    int r;
    if (k->type == K_RATE && v == 0) {
        r = snprintf(buf, n, "auto");
    } else if (k->type == K_HEX) {
        r = snprintf(buf, n, "0x%llX", v);
    } else {
        r = snprintf(buf, n, "%lld", v);
    }
    return r >= 0 && (size_t)r < n;
}

bool cooler_cfg_format(const cooler_cfg_t *cfg, const char *key, char *buf, size_t n)
{
    const key_t_ *k = find(key);
    return k && buf && n && fmt_key(cfg, k, buf, n);
}

void cooler_cfg_foreach(const cooler_cfg_t *cfg,
                        void (*cb)(const char *key, const char *val, void *ctx),
                        void *ctx)
{
    char buf[24];
    for (size_t i = 0; i < NKEYS; i++) {
        if (fmt_key(cfg, &KEYS[i], buf, sizeof buf)) {
            cb(KEYS[i].name, buf, ctx);
        }
    }
}
