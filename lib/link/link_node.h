/*
 * Generic node side of the serial link: hello, hb and cmd/rep. Platform-free,
 * no allocation, fire-and-forget: nothing here waits for the CM5.
 * See docs/dash/link-protocol.md.
 */
#ifndef LINK_NODE_H
#define LINK_NODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp32kit/cmd.h"

#define LINK_NODE_CAPTURE_MAX 1536   /* captured command output, truncated beyond */
#define LINK_NODE_CMD_MAX     256    /* longest accepted cmd line */
/* worst case every captured byte is escaped to two, plus the rep framing */
#define LINK_NODE_REP_MAX     (2 * LINK_NODE_CAPTURE_MAX + 96)

typedef struct {
    const cmd_t *cmds;
    size_t       ncmds;
    const char  *node, *side, *fw;
    uint32_t     last_hb_ms, last_hello_ms;
    bool         cm5_seen;
    void       (*write)(void *user, const char *buf, size_t n);
    void        *user;
    /* private */
    bool         hello_sent;
    bool         in_cmd;
    size_t       cap_len;
    char         cap[LINK_NODE_CAPTURE_MAX];
    char         cmdline[LINK_NODE_CMD_MAX];   /* cmd_dispatch tokenises in place */
    char         rep[LINK_NODE_REP_MAX];
} link_node_t;

/* Clears the session state; cmds/node/side/fw/write/user are set by the caller. */
void link_node_init(link_node_t *n, uint32_t now_ms);

/* Handles hb, and cmd (dispatch + rep). Anything else is ignored. */
void link_node_on_line(link_node_t *n, const char *line, uint32_t now_ms);

/* True on the first call and then every LINK_HELLO_PERIOD_MS; writes the hello. */
bool link_node_hello_due(link_node_t *n, uint32_t now_ms);

/* An hb arrived within LINK_LOST_MS. For status output only. */
bool link_node_cm5_up(const link_node_t *n, uint32_t now_ms);

/* Pass as cooler_cmd_ctx_t.print with .user = the link_node_t*. */
void link_node_print(void *user, const char *s);

#endif
