#include "alarm_state.h"

static uint32_t age_of(uint32_t now, uint32_t then)
{
    /* uint32 -> int32 of the wrapped difference: implementation-defined above 2^31 - 1
     * in C99, but two's complement wrap on every supported compiler. */
    const int32_t d = (int32_t)(now - then);
    return d < 0 ? 0u : (uint32_t)d;
}

static alarm_kind_t classify(const cooler_status_t *st)
{
    switch (st->src) {
    case SRC_CFG_INVALID:
        return ALARM_CFG_INVALID;
    case SRC_BUS_OFF:
        return ALARM_BUS_OFF;
    case SRC_WAITING:
        return st->in_grace ? ALARM_NONE : ALARM_NO_DATA;   /* boot grace: not yet an alarm */
    case SRC_STALE:
        return ALARM_NO_DATA;
    case SRC_FAULT:
        return ALARM_SENSOR_FAULT;
    case SRC_OK:
    default:
        return st->band == BAND_TOO_HOT ? ALARM_TOO_HOT : ALARM_NONE;
    }
}

void alarm_state_init(alarm_state_t *a, const cooler_cfg_t *cfg)
{
    a->cfg = cfg;
    a->kind = ALARM_NONE;
    a->acked = false;
    a->ack_ms = 0;
    a->blink_ms = 0;
    a->absent = false;
    a->absent_ms = 0;
    a->blink_on = false;
    a->warn_hot = false;
}

void alarm_state_update(alarm_state_t *a, const cooler_status_t *st, uint32_t now_ms)
{
    const alarm_kind_t cond = classify(st);

    a->warn_hot = st->src == SRC_OK && st->band == BAND_HOT;

    if (cond != ALARM_NONE) {
        a->absent = false;
        if (cond != a->kind) {                  /* a new kind (or a fresh alarm) */
            a->kind = cond;
            a->acked = false;
            a->blink_ms = now_ms;
        }
    } else if (a->kind != ALARM_NONE) {
        if (!a->absent) {
            a->absent = true;
            a->absent_ms = now_ms;
        }
        if (age_of(now_ms, a->absent_ms) >= a->cfg->clear_holdoff_ms) {
            a->kind = ALARM_NONE;
            a->acked = false;
            a->absent = false;
        }
    }

    if (a->acked && age_of(now_ms, a->ack_ms) >= a->cfg->ack_ms) {
        a->acked = false;
    }

    /* Rebase blink_ms by whole periods so the elapsed time stays small and the signed
     * clamp in age_of never freezes the blink. A now_ms behind blink_ms only shifts the
 * blink phase once; it never stops it. */
    const uint32_t blink_age = now_ms - a->blink_ms;
    if (blink_age >= ALARM_BLINK_PERIOD_MS) {
        a->blink_ms += blink_age - blink_age % ALARM_BLINK_PERIOD_MS;
    }
    a->blink_on = a->kind != ALARM_NONE && !a->acked &&
                  now_ms - a->blink_ms < ALARM_BLINK_PERIOD_MS / 2;
}

void alarm_state_ack(alarm_state_t *a, uint32_t now_ms)
{
    if (a->kind == ALARM_NONE) {
        return;
    }
    a->acked = true;
    a->ack_ms = now_ms;
    a->blink_on = false;
}

alarm_kind_t alarm_state_kind(const alarm_state_t *a)   { return a->kind; }
bool alarm_state_acked(const alarm_state_t *a)          { return a->acked; }
bool alarm_state_blink_on(const alarm_state_t *a)       { return a->blink_on; }
bool alarm_state_warn_hot(const alarm_state_t *a)       { return a->warn_hot; }

const char *alarm_kind_text(alarm_kind_t k)
{
    switch (k) {
    case ALARM_NO_DATA:      return "NO DATA";
    case ALARM_SENSOR_FAULT: return "SENSOR FAULT";
    case ALARM_BUS_OFF:      return "BUS OFF";
    case ALARM_TOO_HOT:      return "TOO HOT";
    case ALARM_CFG_INVALID:  return "CONFIG INVALID";
    case ALARM_NONE:         break;
    }
    return "";
}
