/*
 * Line-atomic transmit for the serial link. A line is never cut: whatever the
 * writer does not accept is kept as a pending tail and flushed by later polls;
 * a new line that does not fit behind a pending one is dropped whole.
 * Platform-free, no allocation, never blocks.
 */
#ifndef LINK_TX_H
#define LINK_TX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link_proto.h"

/* Returns the bytes written (0 or more; 0 for "would block"), or -1 on error. */
typedef int (*link_write_fn)(void *user, const char *buf, size_t len);

typedef struct {
    link_write_fn write;
    void         *user;
    char          tail[LINK_LINE_MAX];
    size_t        len, off;     /* pending tail is tail[off..len) */
    uint32_t      dropped;      /* lines dropped whole */
    bool          resync;       /* a broken line went out: start the next with '\n' */
} link_tx_t;

void link_tx_init(link_tx_t *t, link_write_fn w, void *user);

/* Flush the pending tail as far as the writer accepts. */
void link_tx_poll(link_tx_t *t);

/*
 * `line` is a complete line including its '\n'. Returns false (and counts it
 * in `dropped`) if it was dropped: too long, a tail still pending, or a writer
 * error. A partly written line returns true; its rest goes out on later polls.
 */
bool link_tx_send(link_tx_t *t, const char *line, size_t len);

#endif /* LINK_TX_H */
