/*
 * fake_source.c - a 60 s cycle that walks the cooler through every state:
 *
 *    0 .. 25 s   motor 20 -> 95 C   (COOL, NORMAL, HOT, TOO HOT; pump, fan on)
 *   25 .. 45 s   motor 95 -> 30 C   (back down; outputs off on hysteresis)
 *   45 .. 51 s   no samples         (stale after stale_ms: NO DATA)
 *   51 .. 55 s   motor 250 C        (sensor open: SENSOR FAULT)
 *   55 .. 60 s   motor 30 -> 20 C   (recovers, back to the start value)
 *
 * Heatsink = motor - 15, clamped to the int8 range of the sample (so 235 C
 * during the sensor-open stretch reads 127).
 */
#include "fake_source.h"

#include "sdkconfig.h"
#include "sevcon_tpdo.h"

#define PERIOD_MS 250u
#define CYCLE_MS  60000u

static uint32_t s_t0;
static uint32_t s_next;

void fake_source_init(uint32_t now_ms)
{
    s_t0 = now_ms;
    s_next = now_ms;
}

/* Linear from a (at t = t0) to b (at t = t1), t in ms. */
static int32_t ramp(uint32_t t, uint32_t t0, uint32_t t1, int32_t a, int32_t b)
{
    return a + (b - a) * (int32_t)(t - t0) / (int32_t)(t1 - t0);
}

void fake_source_poll(cooler_t *cooler, uint32_t now_ms)
{
    if ((int32_t)(now_ms - s_next) < 0) {
        return;
    }
    s_next += PERIOD_MS;
    if ((int32_t)(now_ms - s_next) >= 0) {
        s_next = now_ms + PERIOD_MS;   /* fell behind: do not burst */
    }

    const uint32_t t = (now_ms - s_t0) % CYCLE_MS;
    int32_t motor;
    if (t < 25000u) {
        motor = ramp(t, 0u, 25000u, 20, 95);
    } else if (t < 45000u) {
        motor = ramp(t, 25000u, 45000u, 95, 30);
    } else if (t < 51000u) {
        return;   /* dropout */
    } else if (t < 55000u) {
        motor = 250;
    } else {
        motor = ramp(t, 55000u, CYCLE_MS, 30, 20);
    }

    int32_t hs = motor - 15;
    if (hs > INT8_MAX) {
        hs = INT8_MAX;
    }
    const sevcon_sample_t s = {
        .motor_c = (int16_t)motor,
        .has_heatsink = true,
        .heatsink_c = (int8_t)hs,
    };
    cooler_on_sample(cooler, &s, now_ms);
}
