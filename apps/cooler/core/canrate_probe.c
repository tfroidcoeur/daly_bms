#include "canrate_probe.h"

static const uint32_t CANDIDATES[CANRATE_NUM] = { 250000, 500000, 125000 };

static void new_window(canrate_probe_t *p, uint32_t now_ms)
{
    p->window_ms = now_ms;
    p->frames = 0;
    p->errors = 0;
}

void canrate_probe_init(canrate_probe_t *p, uint32_t now_ms)
{
    p->idx = 0;
    p->locked = false;
    new_window(p, now_ms);
}

uint32_t canrate_probe_feed(canrate_probe_t *p, uint32_t frames_ok, uint32_t errors,
                            uint32_t now_ms)
{
    if (p->locked) {
        return CANDIDATES[p->idx];
    }
    p->frames += frames_ok;
    p->errors += errors;
    /* wrapped uint32 difference read as signed (two's complement wrap, as in cooler.c) */
    if ((int32_t)(now_ms - p->window_ms) >= (int32_t)CANRATE_WINDOW_MS) {
        if (p->frames >= CANRATE_LOCK_FRAMES && p->errors == 0) {
            p->locked = true;
        } else {
            p->idx = (uint8_t)((p->idx + 1) % CANRATE_NUM);
        }
        new_window(p, now_ms);
    }
    return CANDIDATES[p->idx];
}

void canrate_probe_unlock(canrate_probe_t *p, uint32_t now_ms)
{
    p->locked = false;
    new_window(p, now_ms);
}

bool canrate_probe_locked(const canrate_probe_t *p)
{
    return p->locked;
}

uint32_t canrate_probe_rate(const canrate_probe_t *p)
{
    return CANDIDATES[p->idx];
}
