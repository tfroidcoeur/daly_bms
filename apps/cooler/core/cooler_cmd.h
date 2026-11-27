/*
 * Console commands: cfg show | cfg set <key> <value> | cfg reset |
 * out pump|fan on|off|auto | status. Platform-free; output goes through a sink.
 *
 * esp32kit/cmd.h's cmd_fn_t carries no context, so the commands reach their state
 * through one file-static pointer set by cooler_cmd_bind().
 */
#ifndef COOLER_CMD_H
#define COOLER_CMD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp32kit/cmd.h"
#include "cooler.h"

typedef struct {
    cooler_cfg_t *cfg;
    cooler_t     *cooler;
    void        (*print)(void *user, const char *s);   /* one line per call, no newline */
    bool        (*persist)(const cooler_cfg_t *cfg, void *user);   /* may be NULL */
    uint32_t    (*now_ms)(void *user);
    void         *user;
} cooler_cmd_ctx_t;

/* Make `ctx` the context of the command table and return the table. */
const cmd_t *cooler_cmd_bind(cooler_cmd_ctx_t *ctx, size_t *n);

#endif /* COOLER_CMD_H */
