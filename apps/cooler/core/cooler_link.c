#include "cooler_link.h"

#include <string.h>

#include "link_json.h"

static const char *const SRC_NAMES[] = { "ok", "waiting", "stale", "fault", "bus_off", "cfg_invalid" };
static const char *const BAND_NAMES[] = { "cool", "normal", "hot", "too_hot" };
static const char *const OVR_NAMES[] = { "auto", "on", "off" };

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))

static bool name_to_idx(const char *const *names, size_t n, const char *s, int *out)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(names[i], s) == 0) {
            *out = (int)i;
            return true;
        }
    }
    return false;
}

static long long age_out(uint32_t v) { return v == UINT32_MAX ? -1 : (long long)v; }
static uint32_t age_in(long long v) { return v < 0 ? UINT32_MAX : (uint32_t)v; }

size_t cooler_link_encode_status(const cooler_status_t *st, uint32_t seq, char *buf, size_t cap)
{
    if ((unsigned)st->src >= NELEM(SRC_NAMES) || (unsigned)st->band >= NELEM(BAND_NAMES) ||
        (unsigned)st->pump_ovr >= NELEM(OVR_NAMES) || (unsigned)st->fan_ovr >= NELEM(OVR_NAMES)) {
        return 0;
    }
    lj_writer_t w;
    lj_begin(&w, buf, cap, "cool");
    lj_int(&w, "seq", seq);
    lj_str(&w, "src", SRC_NAMES[st->src]);
    lj_str(&w, "band", BAND_NAMES[st->band]);
    lj_int(&w, "grace", st->in_grace);
    lj_int(&w, "valid", st->have_valid);
    lj_int(&w, "motor", st->motor_c);
    lj_int(&w, "hs_ok", st->has_heatsink);
    lj_int(&w, "hs", st->heatsink_c);
    lj_int(&w, "pump", st->pump_on);
    lj_int(&w, "fan", st->fan_on);
    lj_str(&w, "pump_ovr", OVR_NAMES[st->pump_ovr]);
    lj_str(&w, "fan_ovr", OVR_NAMES[st->fan_ovr]);
    lj_int(&w, "age", age_out(st->sample_age_ms));
    lj_int(&w, "vage", age_out(st->valid_age_ms));
    lj_int(&w, "min", st->min_c);
    lj_int(&w, "max", st->max_c);
    lj_int(&w, "n", st->sample_count);
    return lj_end(&w);
}

static void cfg_cb(const char *key, const char *val, void *ctx)
{
    lj_str(ctx, key, val);
}

size_t cooler_link_encode_cfg(const cooler_cfg_t *cfg, char *buf, size_t cap)
{
    lj_writer_t w;
    lj_begin(&w, buf, cap, "cfg");
    cooler_cfg_foreach(cfg, cfg_cb, &w);
    return lj_end(&w);
}

bool cooler_link_decode_status(const char *line, cooler_status_t *st, uint32_t *seq)
{
    cooler_status_t s;
    memset(&s, 0, sizeof s);
    char str[24];
    long long sq, motor, hs, age, vage, mn, mx, n, grace, valid, hs_ok, pump, fan;
    int i;

    if (!lj_type_is(line, "cool") || !lj_get_int(line, "seq", &sq) || sq < 0 || sq > UINT32_MAX) {
        return false;
    }
    if (!lj_get_str(line, "src", str, sizeof str) || !name_to_idx(SRC_NAMES, NELEM(SRC_NAMES), str, &i)) {
        return false;
    }
    s.src = (cooler_src_t)i;
    if (!lj_get_str(line, "band", str, sizeof str) || !name_to_idx(BAND_NAMES, NELEM(BAND_NAMES), str, &i)) {
        return false;
    }
    s.band = (cooler_band_t)i;
    if (!lj_get_str(line, "pump_ovr", str, sizeof str) || !name_to_idx(OVR_NAMES, NELEM(OVR_NAMES), str, &i)) {
        return false;
    }
    s.pump_ovr = (cooler_ovr_t)i;
    if (!lj_get_str(line, "fan_ovr", str, sizeof str) || !name_to_idx(OVR_NAMES, NELEM(OVR_NAMES), str, &i)) {
        return false;
    }
    s.fan_ovr = (cooler_ovr_t)i;

    if (!lj_get_int(line, "grace", &grace) || !lj_get_int(line, "valid", &valid) ||
        !lj_get_int(line, "motor", &motor) || !lj_get_int(line, "hs_ok", &hs_ok) ||
        !lj_get_int(line, "hs", &hs) || !lj_get_int(line, "pump", &pump) ||
        !lj_get_int(line, "fan", &fan) || !lj_get_int(line, "age", &age) ||
        !lj_get_int(line, "vage", &vage) || !lj_get_int(line, "min", &mn) ||
        !lj_get_int(line, "max", &mx) || !lj_get_int(line, "n", &n)) {
        return false;
    }
    if (motor < INT16_MIN || motor > INT16_MAX || mn < INT16_MIN || mn > INT16_MAX ||
        mx < INT16_MIN || mx > INT16_MAX || hs < INT8_MIN || hs > INT8_MAX ||
        age > UINT32_MAX || vage > UINT32_MAX || n < 0 || n > UINT32_MAX) {
        return false;
    }
    s.in_grace = grace != 0;
    s.have_valid = valid != 0;
    s.motor_c = (int16_t)motor;
    s.has_heatsink = hs_ok != 0;
    s.heatsink_c = (int8_t)hs;
    s.pump_on = pump != 0;
    s.fan_on = fan != 0;
    s.sample_age_ms = age_in(age);
    s.valid_age_ms = age_in(vage);
    s.min_c = (int16_t)mn;
    s.max_c = (int16_t)mx;
    s.sample_count = (uint32_t)n;
    *st = s;
    *seq = (uint32_t)sq;
    return true;
}

typedef struct {
    const char *line;
    cooler_cfg_t *cfg;
    bool ok;
} dec_t;

static void dec_cb(const char *key, const char *val, void *ctx)
{
    (void)val;
    dec_t *d = ctx;
    char v[32];
    if (!d->ok || !lj_get_str(d->line, key, v, sizeof v)) {
        return;   /* absent keys keep their default */
    }
    if (!cooler_cfg_put(d->cfg, key, v, NULL)) {
        d->ok = false;
    }
}

bool cooler_link_decode_cfg(const char *line, cooler_cfg_t *cfg)
{
    if (!lj_type_is(line, "cfg")) {
        return false;
    }
    cooler_cfg_t c;
    cooler_cfg_defaults(&c);
    dec_t d = { line, &c, true };
    cooler_cfg_foreach(&c, dec_cb, &d);
    if (!d.ok || cooler_cfg_validate(&c) != NULL) {
        return false;
    }
    *cfg = c;
    return true;
}
