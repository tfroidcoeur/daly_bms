#include "bms_decode.h"

#include <string.h>

#include "cJSON.h"

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

/* A number that is an integer within [lo, hi]. */
static bool num_ok(const cJSON *it, long long lo, long long hi, long long *v)
{
    if (!cJSON_IsNumber(it)) {
        return false;
    }
    const double d = it->valuedouble;
    /* The range test comes first so the cast below is always defined. */
    if (!(d >= (double)lo && d <= (double)hi) || d != (double)(long long)d) {
        return false;
    }
    *v = (long long)d;
    return true;
}

static bool get_num(const cJSON *o, const char *key, long long lo, long long hi,
                    long long *v)
{
    return num_ok(get(o, key), lo, hi, v);
}

static bool get_bool(const cJSON *o, const char *key, bool *v)
{
    const cJSON *it = get(o, key);
    if (!cJSON_IsBool(it)) {
        return false;
    }
    *v = cJSON_IsTrue(it);
    return true;
}

/* Optional integer: null -> *valid false; absent or wrong type -> failure. */
static bool get_opt(const cJSON *o, const char *key, long long lo, long long hi,
                    bool *valid, long long *v)
{
    if (cJSON_IsNull(get(o, key))) {
        *valid = false;
        *v = 0;
        return true;
    }
    *valid = true;
    return get_num(o, key, lo, hi, v);
}

static bool decode_state(const cJSON *o, uint8_t *out)
{
    const cJSON *it = get(o, "state");
    if (!cJSON_IsString(it)) {
        return false;
    }
    if (strcmp(it->valuestring, "charging") == 0) {
        *out = 1;
    } else if (strcmp(it->valuestring, "discharging") == 0) {
        *out = 2;
    } else if (strcmp(it->valuestring, "idle") == 0) {
        *out = 0;
    } else {
        return false;
    }
    return true;
}

static bool decode_pack(const cJSON *o, bms_pack_t *p, bool charger)
{
    long long v;
    bool valid;

    if (!cJSON_IsObject(o) || !get_bool(o, "online", &p->online)) {
        return false;
    }
    if (!p->online) {
        return true;
    }

    if (!get_opt(o, "soc_x10", 0, 65535, &valid, &v)) return false;
    p->soc_valid = valid;
    p->soc_pct_x10 = (uint16_t)v;
    if (!get_opt(o, "mv", INT32_MIN, INT32_MAX, &valid, &v)) return false;
    p->pack_mv = (int32_t)v;
    if (!get_opt(o, "ma", INT32_MIN, INT32_MAX, &valid, &v)) return false;
    p->pack_ma = (int32_t)v;
    /* "w" is derived from mv and ma; nothing to store. */

    if (!decode_state(o, &p->charge_state)) return false;
    if (!get_bool(o, "chg_mos", &p->chg_mos)) return false;
    if (!get_bool(o, "dsg_mos", &p->dsg_mos)) return false;
    p->charger_present = charger;

    if (!get_opt(o, "cycles", 0, 65535, &valid, &v)) return false;
    p->cycles_valid = valid;
    p->cycles = (uint16_t)v;
    if (!get_num(o, "remaining_mah", 0, UINT32_MAX, &v)) return false;
    p->remaining_mah = (uint32_t)v;

    if (!get_opt(o, "cell_min_mv", 0, 65535, &valid, &v)) return false;
    p->cell_min_mv = (uint16_t)v;
    if (!get_opt(o, "cell_max_mv", 0, 65535, &valid, &v)) return false;
    p->cell_max_mv = (uint16_t)v;

    bool vmin, vmax;
    if (!get_opt(o, "temp_min_c", -128, 127, &vmin, &v)) return false;
    p->temp_min_c = (int8_t)v;
    if (!get_opt(o, "temp_max_c", -128, 127, &vmax, &v)) return false;
    p->temp_max_c = (int8_t)v;
    p->temp_minmax_valid = vmin && vmax;

    const cJSON *cells = get(o, "cells_mv");
    if (cJSON_IsArray(cells)) {
        const int n = cJSON_GetArraySize(cells);
        if (n < 1 || n > BMS_MAX_CELLS) return false;
        int i = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, cells) {
            if (!num_ok(e, 0, 65535, &v)) return false;
            p->cell_mv[i++] = (uint16_t)v;
        }
        p->cell_count = (uint8_t)n;
        p->cells_valid = true;
    } else if (!cJSON_IsNull(cells)) {
        return false;
    }

    const cJSON *temps = get(o, "temps_c");
    if (cJSON_IsArray(temps)) {
        const int n = cJSON_GetArraySize(temps);
        if (n < 1 || n > BMS_MAX_TEMPS) return false;
        int i = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, temps) {
            if (!num_ok(e, -128, 127, &v)) return false;
            p->temp_c[i++] = (int8_t)v;
        }
        p->temp_count = (uint8_t)n;
        p->temps_valid = true;
    } else if (!cJSON_IsNull(temps)) {
        return false;
    }

    const cJSON *bal = get(o, "balancing");
    if (!cJSON_IsArray(bal)) return false;
    const cJSON *e;
    cJSON_ArrayForEach(e, bal) {
        if (!num_ok(e, 1, BMS_MAX_CELLS, &v)) return false;
        p->balance_bits |= (uint64_t)1 << (unsigned)(v - 1);
    }

    const cJSON *faults = get(o, "faults");
    if (!cJSON_IsArray(faults)) return false;
    cJSON_ArrayForEach(e, faults) {
        if (!get_num(e, "pos", 0, BMS_ALARM_BYTES * 8 - 1, &v)) return false;
        p->alarms[v / 8] |= (uint8_t)(1u << (v % 8));
        p->alarm_active = true;
    }
    return true;
}

static bool decode_obj(const cJSON *root, system_model_t *m, uint32_t *uptime_s)
{
    system_model_t tmp;
    long long v;

    if (!cJSON_IsObject(root) || !get_num(root, "schema", 1, 1, &v)) {
        return false;
    }
    long long up;
    if (!get_num(root, "uptime_s", 0, UINT32_MAX, &up)) {
        return false;
    }
    const cJSON *bank = get(root, "bank");
    bool charger;
    if (!cJSON_IsObject(bank) || !get_bool(bank, "charger", &charger)) {
        return false;
    }
    const cJSON *packs = get(root, "packs");
    if (!cJSON_IsArray(packs) || cJSON_GetArraySize(packs) != BMS_PACK_COUNT) {
        return false;
    }

    bms_model_init(&tmp);
    int i = 0;
    const cJSON *e;
    cJSON_ArrayForEach(e, packs) {
        long long addr;
        if (!get_num(e, "addr", 1, 255, &addr) ||
            addr != tmp.pack[i].addr ||
            !decode_pack(e, &tmp.pack[i], charger)) {
            return false;
        }
        i++;
    }
    *m = tmp;
    if (uptime_s) {
        *uptime_s = (uint32_t)up;
    }
    return true;
}

/* The whole string must be one object; trailing whitespace (a '\n') is fine. */
static cJSON *parse(const char *s)
{
    return cJSON_ParseWithOpts(s, NULL, 1);
}

bool bms_decode_snapshot(const char *json, system_model_t *m, uint32_t *uptime_s)
{
    cJSON *root = parse(json);
    const bool ok = root != NULL && decode_obj(root, m, uptime_s);
    cJSON_Delete(root);
    return ok;
}

bool bms_decode_line(const char *line, system_model_t *m, uint32_t *seq)
{
    cJSON *root = parse(line);
    bool ok = false;
    long long s;

    if (root != NULL) {
        const cJSON *t = get(root, "t");
        if (cJSON_IsString(t) && strcmp(t->valuestring, "bms") == 0 &&
            get_num(root, "seq", 0, UINT32_MAX, &s) &&
            decode_obj(get(root, "s"), m, NULL)) {
            if (seq) {
                *seq = (uint32_t)s;
            }
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}
