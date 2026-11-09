/*
 * Debounced button with short/long press, reported on release. Pure state
 * machine: the caller reads the pin and supplies the time.
 */
#ifndef BUTTON_H
#define BUTTON_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t debounce_us, long_press_us;
    bool     was_down;
    bool     swallow;    /* the press that woke us: its release is no input */
    int64_t  down_at;
    int64_t  last_edge;
} button_t;

/*
 * `down_at_boot`: the button is already down. That is the press that woke us;
 * the wake alone brings the screen up, so its release must not also be input.
 */
void button_init(button_t *b, uint32_t debounce_us, uint32_t long_press_us,
                 bool down_at_boot, int64_t now_us);

/* True once per release, with *long_press set. */
bool button_update(button_t *b, bool down, int64_t now_us, bool *long_press);

#endif /* BUTTON_H */
