#include "backlight_policy.h"

void backlight_state_init(backlight_state_t *s, const backlight_in_t *in, uint32_t now_ms)
{
    s->wake_ms = now_ms;
    s->band    = in->band;
    s->pump_on = in->pump_on;
    s->fan_on  = in->fan_on;
}

int backlight_policy(const backlight_cfg_t *cfg, const backlight_state_t *prev,
                     const backlight_in_t *in, uint32_t now_ms, backlight_state_t *next)
{
    const bool changed = in->band != prev->band || in->pump_on != prev->pump_on
                         || in->fan_on != prev->fan_on;
    const bool wake = in->alarm || in->touched || changed;

    backlight_state_t s = *prev;
    s.band    = in->band;
    s.pump_on = in->pump_on;
    s.fan_on  = in->fan_on;
    if (wake) {
        s.wake_ms = now_ms;
    }

    int pct = cfg->normal_pct;
    if (in->alarm) {
        pct = 100;
    } else if (cfg->dim_after_ms != 0 && now_ms - s.wake_ms >= cfg->dim_after_ms) {
        s.wake_ms = now_ms - cfg->dim_after_ms;   /* hold idle at the threshold */
        pct = cfg->dim_pct < cfg->normal_pct ? cfg->dim_pct : cfg->normal_pct;
    }
    *next = s;
    return pct;
}
