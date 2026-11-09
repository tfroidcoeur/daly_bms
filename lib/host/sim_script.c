#include "sim_script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int sim_script_parse(const char *spec, sim_script_entry_t *out, size_t max,
                     bool *malformed)
{
    int n = 0;
    const char *pos = spec;

    if (malformed) {
        *malformed = false;
    }
    while (pos && *pos && (size_t)n < max) {
        int delay = 0;
        char key = 0;
        if (sscanf(pos, "%d:%c", &delay, &key) != 2) {
            if (malformed) {
                *malformed = true;
            }
            break;
        }
        out[n].delay_ms = delay;
        out[n].key = key;
        n++;
        const char *comma = strchr(pos, ',');
        pos = comma ? comma + 1 : NULL;
    }
    return n;
}

void sim_script_init(sim_script_t *s)
{
    memset(s, 0, sizeof *s);

    char script[256] = { 0 };
    const char *env = getenv("SIM_SCRIPT");
    if (env) {
        snprintf(script, sizeof script, "%s", env);
    }
    s->n_steps = sim_script_parse(script, s->steps, SIM_SCRIPT_MAX_STEPS, NULL);
    s->shot_dir = getenv("SIM_SHOT_DIR");
    s->quit_ms = getenv("SIM_QUIT_MS") ? (uint32_t)atoi(getenv("SIM_QUIT_MS")) : 0;
}

bool sim_script_step(sim_script_t *s, uint32_t now_ms,
                     const sim_script_hooks_t *h, void *ctx)
{
    /* Schedule one step at a time, timed from when it is picked up. */
    if (!s->pending && s->next < s->n_steps) {
        s->next_at = now_ms + (uint32_t)s->steps[s->next].delay_ms;
        s->key = s->steps[s->next].key;
        s->next++;
        s->pending = true;
    }
    if (s->pending && now_ms >= s->next_at) {
        if (h->prepare) {
            h->prepare(ctx);
        }
        if (s->shot_dir && h->shot) {
            char path[320];
            snprintf(path, sizeof path, "%s/%02d-%s.ppm", s->shot_dir,
                     s->step_no, h->tag ? h->tag(ctx) : "page");
            h->shot(path, false, ctx);
        }
        s->step_no++;
        if (h->on_key) {
            h->on_key(s->key, ctx);
        }
        s->pending = false;
    }
    if (s->quit_ms && now_ms >= s->quit_ms) {
        if (s->shot_dir && h->shot) {
            char path[320];
            snprintf(path, sizeof path, "%s/%02d-final.ppm", s->shot_dir,
                     s->step_no);
            if (h->prepare) {
                h->prepare(ctx);
            }
            h->shot(path, true, ctx);
        }
        return false;
    }
    return true;
}
