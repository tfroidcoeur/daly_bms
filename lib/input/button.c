#include "button.h"

void button_init(button_t *b, uint32_t debounce_us, uint32_t long_press_us,
                 bool down_at_boot, int64_t now_us)
{
    b->debounce_us   = debounce_us;
    b->long_press_us = long_press_us;
    b->was_down      = false;
    b->swallow       = false;
    b->down_at       = 0;
    b->last_edge     = 0;
    if (down_at_boot) {
        b->was_down  = true;
        b->swallow   = true;
        b->last_edge = now_us;
    }
}

bool button_update(button_t *b, bool down, int64_t now_us, bool *long_press)
{
    if (down == b->was_down || now_us - b->last_edge < (int64_t)b->debounce_us) {
        return false;
    }
    b->last_edge = now_us;
    b->was_down  = down;

    if (down) {
        b->down_at = now_us;
        return false;             /* report on release, so we can time the hold */
    }
    if (b->swallow) {
        b->swallow = false;
        return false;
    }
    *long_press = (now_us - b->down_at) >= (int64_t)b->long_press_us;
    return true;
}
