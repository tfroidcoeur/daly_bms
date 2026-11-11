#include "link_node.h"

#include <string.h>

#include "link_json.h"
#include "link_proto.h"

#define CMD_LINE_MAX 256
/* worst case every captured byte is escaped to two */
#define REP_MAX (2 * LINK_NODE_CAPTURE_MAX + 96)

void link_node_init(link_node_t *n, uint32_t now_ms)
{
    n->last_hb_ms = now_ms;
    n->last_hello_ms = now_ms;
    n->cm5_seen = false;
    n->hello_sent = false;
    n->in_cmd = false;
    n->cap_len = 0;
    n->cap[0] = '\0';
}

void link_node_print(void *user, const char *s)
{
    link_node_t *n = user;
    if (!n || !s || !n->in_cmd) {
        return;
    }
    size_t room = LINK_NODE_CAPTURE_MAX - 1 - n->cap_len;
    if (n->cap_len > 0 && room > 0) {
        n->cap[n->cap_len++] = '\n';
        room--;
    }
    size_t l = strlen(s);
    if (l > room) {
        l = room;
    }
    memcpy(n->cap + n->cap_len, s, l);
    n->cap_len += l;
    n->cap[n->cap_len] = '\0';
}

static void handle_cmd(link_node_t *n, const char *line)
{
    long long id;
    char cl[CMD_LINE_MAX];
    if (!lj_get_int(line, "id", &id) || !lj_get_str(line, "line", cl, sizeof cl)) {
        return;
    }
    n->cap_len = 0;
    n->cap[0] = '\0';
    n->in_cmd = true;
    int rc = n->cmds ? cmd_dispatch(n->cmds, n->ncmds, cl) : CMD_UNKNOWN;
    n->in_cmd = false;

    char out[REP_MAX];
    lj_writer_t w;
    lj_begin(&w, out, sizeof out, "rep");
    lj_int(&w, "id", id);
    lj_int(&w, "rc", rc);
    lj_str(&w, "text", n->cap);
    size_t len = lj_end(&w);
    if (len && n->write) {
        n->write(n->user, out, len);
    }
}

void link_node_on_line(link_node_t *n, const char *line, uint32_t now_ms)
{
    if (lj_type_is(line, "hb")) {
        n->cm5_seen = true;
        n->last_hb_ms = now_ms;
    } else if (lj_type_is(line, "cmd")) {
        handle_cmd(n, line);
    }
}

bool link_node_hello_due(link_node_t *n, uint32_t now_ms)
{
    if (n->hello_sent && (uint32_t)(now_ms - n->last_hello_ms) < LINK_HELLO_PERIOD_MS) {
        return false;
    }
    n->hello_sent = true;
    n->last_hello_ms = now_ms;

    char out[192];
    lj_writer_t w;
    lj_begin(&w, out, sizeof out, "hello");
    lj_int(&w, "v", LINK_PROTO_VERSION);
    lj_str(&w, "node", n->node ? n->node : "");
    lj_str(&w, "side", n->side ? n->side : "");
    lj_str(&w, "fw", n->fw ? n->fw : "");
    size_t len = lj_end(&w);
    if (len && n->write) {
        n->write(n->user, out, len);
    }
    return true;
}

bool link_node_cm5_up(const link_node_t *n, uint32_t now_ms)
{
    return n->cm5_seen && (uint32_t)(now_ms - n->last_hb_ms) < LINK_LOST_MS;
}
