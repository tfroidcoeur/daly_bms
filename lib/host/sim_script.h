/*
 * Unattended input for the GUI simulators (screenshots, regression checks):
 *
 *   SIM_SCRIPT="3000:n,1500:n,1500:N"   delay_ms:key pairs, applied in order;
 *                                       each delay counts from the previous step
 *   SIM_SHOT_DIR=shots                  write a PPM before each scripted key
 *   SIM_QUIT_MS=12000                   stop after this long
 *
 * No SDL or LVGL here; the app supplies the hooks.
 */
#ifndef SIM_SCRIPT_H
#define SIM_SCRIPT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIM_SCRIPT_MAX_STEPS 64

typedef struct {
    int  delay_ms;
    char key;
} sim_script_entry_t;

typedef struct {
    sim_script_entry_t steps[SIM_SCRIPT_MAX_STEPS];
    int      n_steps;
    int      next;            /* next entry to schedule */
    bool     pending;
    uint32_t next_at;
    char     key;
    int      step_no;
    const char *shot_dir;     /* NULL: no screenshots */
    uint32_t quit_ms;         /* 0: never */
} sim_script_t;

typedef struct {
    /* Optional: bring the display up to date before a screenshot. */
    void (*prepare)(void *ctx);
    /* Optional: short name for the screenshot file ("page", "cells", ...). */
    const char *(*tag)(void *ctx);
    /* Write a screenshot; `final` is true for the SIM_QUIT_MS one. */
    bool (*shot)(const char *path, bool final, void *ctx);
    /* Deliver a scripted key press. */
    void (*on_key)(char key, void *ctx);
} sim_script_hooks_t;

/*
 * Parse "delay:key,delay:key,...". Returns the number of well-formed leading
 * entries stored (at most `max`); parsing stops at the first malformed one,
 * and *malformed (if non-NULL) says whether that was why.
 */
int sim_script_parse(const char *spec, sim_script_entry_t *out, size_t max,
                     bool *malformed);

/* Read SIM_SCRIPT / SIM_SHOT_DIR / SIM_QUIT_MS. */
void sim_script_init(sim_script_t *s);

/*
 * Call once per main-loop iteration. Applies a due step (prepare, shot, then
 * key) and the final screenshot at SIM_QUIT_MS. Returns false once SIM_QUIT_MS
 * has passed.
 */
bool sim_script_step(sim_script_t *s, uint32_t now_ms,
                     const sim_script_hooks_t *h, void *ctx);

#endif /* SIM_SCRIPT_H */
