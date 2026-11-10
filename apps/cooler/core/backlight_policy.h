/* When the display backlight dims, and back to full brightness. No I/O: the port applies the result. */
#ifndef BACKLIGHT_POLICY_H
#define BACKLIGHT_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#include "cooler.h"

typedef struct {
    uint32_t dim_after_ms;      /* idle time before dimming; 0 = never dim */
    int      normal_pct;        /* 0..100 */
    int      dim_pct;           /* 0..100; never brighter than normal_pct */
} backlight_cfg_t;

/* What the policy looks at, sampled once per loop. */
typedef struct {
    bool          alarm;        /* any alarm showing, acknowledged or not */
    bool          touched;      /* a tap since the previous call */
    cooler_band_t band;
    bool          pump_on, fan_on;
} backlight_in_t;

typedef struct {
    uint32_t      wake_ms;      /* last activity */
    cooler_band_t band;         /* as of the previous call, for change detection */
    bool          pump_on, fan_on;
} backlight_state_t;

/* Start awake at now_ms, with `in` as the baseline (so it is not a change). */
void backlight_state_init(backlight_state_t *s, const backlight_in_t *in, uint32_t now_ms);

/*
 * Pure: the brightness for this moment, and the state for the next call in *next
 * (may be the same object as prev).
 *
 *   alarm                              -> 100, and the idle timer restarts
 *   touch, band or output change       -> normal_pct, the idle timer restarts
 *   idle >= dim_after_ms (if not 0)    -> min(dim_pct, normal_pct)
 *   otherwise                          -> normal_pct
 *
 * Wrap-safe: once dimmed, the idle time is held at dim_after_ms, so it never
 * wraps back below the threshold however long the display stays idle.
 */
int backlight_policy(const backlight_cfg_t *cfg, const backlight_state_t *prev,
                     const backlight_in_t *in, uint32_t now_ms, backlight_state_t *next);

#endif /* BACKLIGHT_POLICY_H */
