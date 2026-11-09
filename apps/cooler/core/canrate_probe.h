/* Auto-baud decision. The port only reconfigures the CAN peripheral to the rate returned. */
#ifndef CANRATE_PROBE_H
#define CANRATE_PROBE_H

#include <stdbool.h>
#include <stdint.h>

#define CANRATE_WINDOW_MS   1000u
#define CANRATE_LOCK_FRAMES 3u
#define CANRATE_NUM         3

typedef struct {
    uint8_t  idx;               /* into the candidate list 250k, 500k, 125k */
    bool     locked;
    uint32_t window_ms;         /* start of the current window */
    uint32_t frames, errors;    /* accumulated in the current window */
} canrate_probe_t;

void canrate_probe_init(canrate_probe_t *p, uint32_t now_ms);

/*
 * Call periodically with the counts since the previous call. Returns the bitrate
 * the port should be on now. A window ends CANRATE_WINDOW_MS after it began; it
 * locks with >= 3 good frames and no errors, else moves to the next candidate.
 */
uint32_t canrate_probe_feed(canrate_probe_t *p, uint32_t frames_ok, uint32_t errors,
                            uint32_t now_ms);

/* Resume probing, starting a fresh window on the current rate. */
void canrate_probe_unlock(canrate_probe_t *p, uint32_t now_ms);

bool     canrate_probe_locked(const canrate_probe_t *p);
uint32_t canrate_probe_rate(const canrate_probe_t *p);

#endif /* CANRATE_PROBE_H */
