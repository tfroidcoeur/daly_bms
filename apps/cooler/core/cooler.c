#include "cooler.h"

#include <string.h>

/* The Sevcon 4600h sub 3 range limits: the reading when the sensor is open or shorted. */
#define SENSOR_FAULT_LOW  (-50)
#define SENSOR_FAULT_HIGH 250

/* Wrap-safe elapsed time; a timestamp slightly in the future counts as 0. */
static uint32_t age_of(uint32_t now, uint32_t then)
{
    /* uint32 -> int32 of the wrapped difference: implementation-defined above 2^31 - 1
     * in C99, but two's complement wrap on every supported compiler. */
    const int32_t d = (int32_t)(now - then);
    return d < 0 ? 0u : (uint32_t)d;
}

static bool is_fault(const cooler_cfg_t *c, int16_t temp)
{
    return temp <= SENSOR_FAULT_LOW || temp >= SENSOR_FAULT_HIGH ||
           temp < c->min_valid || temp > c->max_valid;
}

/* The reading the outputs and band are based on, if any. */
static const sevcon_sample_t *current(const cooler_t *t)
{
    if (t->have_sample && !is_fault(t->cfg, t->last.motor_c)) {
        return &t->last;
    }
    return t->have_valid ? &t->valid : NULL;
}

static cooler_band_t band_of(const cooler_cfg_t *c, int16_t temp)
{
    if (temp < c->cool_max) {
        return BAND_COOL;
    }
    if (temp < c->hot_min) {
        return BAND_NORMAL;
    }
    if (temp < c->too_hot_min) {
        return BAND_HOT;
    }
    return BAND_TOO_HOT;
}

static void update(cooler_t *t, uint32_t now)
{
    const cooler_cfg_t *c = t->cfg;
    const sevcon_sample_t *cur = current(t);

    for (int i = 0; i < 2; i++) {
        if (t->ovr[i] != OVR_AUTO && age_of(now, t->ovr_ms[i]) >= c->override_ms) {
            t->ovr[i] = OVR_AUTO;
        }
    }

    /* Latch the end of the boot grace as soon as it is seen, whatever the source state,
     * so a wrapping clock cannot bring it back. A first sample or a real spell (invalid
     * config, bus off) also ends it: after a spell, no sample means STALE, not OFF. */
    const bool cfg_bad = cooler_cfg_validate(c) != NULL;
    if (!t->grace_over &&
        (t->have_sample || cfg_bad || t->bus_off ||
         age_of(now, t->boot_ms) >= c->boot_grace_ms)) {
        t->grace_over = true;
    }

    if (cfg_bad) {
        t->src = SRC_CFG_INVALID;       /* thresholds cannot be trusted to decide */
    } else if (t->bus_off) {
        t->src = SRC_BUS_OFF;
    } else if (!t->have_sample) {
        if (t->stale_latched || (t->grace_over && c->boot_grace_ms != 0)) {
            t->stale_latched = true;    /* no frame ever came: only a sample clears this */
            t->src = SRC_STALE;
        } else {                        /* boot grace, or no grace configured: WAITING */
            t->src = SRC_WAITING;
        }
    } else if (t->stale_latched || age_of(now, t->last_ms) >= c->stale_ms) {
        /* Latched: once stale, only a new sample clears it. The signed age wraps
         * after 2^31 ms and would otherwise report a long-dead source as fresh. */
        t->stale_latched = true;
        t->src = SRC_STALE;
    } else if (is_fault(c, t->last.motor_c)) {
        t->src = SRC_FAULT;
    } else {
        t->src = SRC_OK;
    }

    /* Recovery hold-off: after any spell where the source was lost, outputs stay ON until
     * it has been continuously OK for clear_holdoff_ms. This stops a flapping sensor or
     * bus from toggling the pump and fan. Plain WAITING (boot grace) is not a spell. */
    if (t->src == SRC_OK) {
        if (!t->ok_run) {
            t->ok_run = true;
            t->ok_since_ms = now;
        }
        if (t->recovering && age_of(now, t->ok_since_ms) >= c->clear_holdoff_ms) {
            t->recovering = false;
        }
    } else {
        t->ok_run = false;
        if (t->src != SRC_WAITING) {
            t->recovering = true;
        }
    }
    const bool safe = t->src == SRC_OK && !t->recovering;
    const bool grace = t->src == SRC_WAITING && !t->grace_over;   /* inside the boot grace */

    t->band = cur ? band_of(c, cur->motor_c) : BAND_NORMAL;

    /* Overheating: a manual OFF is cancelled (not parked), so it cannot come back
     * when the temperature drops again. An ON override is kept. */
    if (t->band == BAND_TOO_HOT) {
        for (int i = 0; i < 2; i++) {
            if (t->ovr[i] == OVR_OFF) {
                t->ovr[i] = OVR_AUTO;
            }
        }
    }

    const int16_t on[2]  = { c->pump_on, c->fan_on };
    const int16_t off[2] = { c->pump_off, c->fan_off };
    for (int i = 0; i < 2; i++) {
        if (grace) {
            t->auto_on[i] = false;       /* boot grace: AUTO is OFF */
        } else if (!safe || !cur) {
            /* No trustworthy temperature: fail toward ON. Because the hysteresis state
             * is forced ON here, a reading between off and on after recovery stays ON. */
            t->auto_on[i] = true;
        } else if (cur->motor_c >= on[i]) {
            t->auto_on[i] = true;
        } else if (cur->motor_c <= off[i]) {
            t->auto_on[i] = false;
        }

        bool out;
        if (grace) {
            out = t->ovr[i] == OVR_ON;   /* manual ON still works, anything else is OFF */
        } else if (!safe || t->band == BAND_TOO_HOT) {
            out = true;                  /* fail-safe and overheating beat everything */
        } else if (t->ovr[i] == OVR_ON) {
            out = true;
        } else if (t->ovr[i] == OVR_OFF) {
            out = false;
        } else {
            out = t->auto_on[i];
        }
        if (out != t->out[i]) {
            t->out[i] = out;
            t->changed_ms[i] = now;
        }
    }
}

void cooler_init(cooler_t *t, const cooler_cfg_t *cfg, uint32_t now_ms)
{
    memset(t, 0, sizeof *t);
    t->cfg = cfg;
    t->boot_ms = now_ms;
    for (int i = 0; i < 2; i++) {
        t->auto_on[i] = true;                /* update() decides: OFF in the boot grace, else ON */
        t->out[i] = true;
        t->changed_ms[i] = now_ms;
        t->ovr[i] = OVR_AUTO;
    }
    t->src = SRC_WAITING;
    t->band = BAND_NORMAL;
    update(t, now_ms);
}

void cooler_on_sample(cooler_t *t, const sevcon_sample_t *s, uint32_t now_ms)
{
    t->last = *s;
    t->last_ms = now_ms;
    t->have_sample = true;
    t->stale_latched = false;
    t->samples++;
    if (!is_fault(t->cfg, s->motor_c)) {
        t->valid = *s;
        t->valid_ms = now_ms;
        if (!t->have_valid) {
            t->min_c = t->max_c = s->motor_c;
            t->have_valid = true;
        } else {
            if (s->motor_c < t->min_c) {
                t->min_c = s->motor_c;
            }
            if (s->motor_c > t->max_c) {
                t->max_c = s->motor_c;
            }
        }
    }
    update(t, now_ms);
}

void cooler_set_bus_off(cooler_t *t, bool bus_off, uint32_t now_ms)
{
    t->bus_off = bus_off;
    update(t, now_ms);
}

void cooler_tick(cooler_t *t, uint32_t now_ms)
{
    update(t, now_ms);
}

bool cooler_set_override(cooler_t *t, cooler_out_t which, cooler_ovr_t ovr, uint32_t now_ms)
{
    /* The enums come from callers (the console); an out-of-range value must not index
     * past the two-element arrays. Compared as int: the underlying type is
     * implementation-defined. */
    if ((int)which < 0 || (int)which > (int)COOLER_FAN ||
        (int)ovr < (int)OVR_AUTO || (int)ovr > (int)OVR_OFF) {
        return false;
    }
    update(t, now_ms);                  /* so the band below is current */
    if (ovr == OVR_OFF && t->band == BAND_TOO_HOT) {
        return false;                   /* never switch a cooler off while overheating */
    }
    t->ovr[which] = ovr;
    t->ovr_ms[which] = now_ms;
    update(t, now_ms);
    return true;
}

void cooler_get_status(const cooler_t *t, uint32_t now_ms, cooler_status_t *out)
{
    const sevcon_sample_t *cur = current(t);

    memset(out, 0, sizeof *out);
    out->src = t->src;
    out->band = t->band;
    out->in_grace = t->src == SRC_WAITING && !t->grace_over;
    out->have_valid = cur != NULL;
    if (cur) {
        out->motor_c = cur->motor_c;
        out->has_heatsink = cur->has_heatsink;
        out->heatsink_c = cur->heatsink_c;
        out->min_c = t->min_c;
        out->max_c = t->max_c;
    }
    out->pump_on = t->out[COOLER_PUMP];
    out->fan_on = t->out[COOLER_FAN];
    out->pump_ovr = t->ovr[COOLER_PUMP];
    out->fan_ovr = t->ovr[COOLER_FAN];
    out->sample_age_ms = t->have_sample ? age_of(now_ms, t->last_ms) : UINT32_MAX;
    out->valid_age_ms = t->have_valid ? age_of(now_ms, t->valid_ms) : UINT32_MAX;
    out->sample_count = t->samples;
    out->pump_changed_ms = t->changed_ms[COOLER_PUMP];
    out->fan_changed_ms = t->changed_ms[COOLER_FAN];
}
