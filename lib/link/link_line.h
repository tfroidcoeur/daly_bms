/*
 * Line assembler for the serial link: collects bytes into one '\n'-terminated
 * line at a time. Platform-free, no allocation; the caller owns the buffer.
 */
#ifndef LINK_LINE_H
#define LINK_LINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *buf;
    size_t cap, len;
    bool overflow;     /* discarding the rest of an over-long line */
    uint32_t dropped;  /* count of over-long lines discarded */
} link_line_t;

/* buf must hold cap bytes; the longest line is cap - 1 characters. */
void link_line_init(link_line_t *l, char *buf, size_t cap);

/*
 * Feed bytes. Returns a NUL-terminated line (without its "\r\n") once one is
 * complete, else NULL. *used is how many bytes were consumed; call again with
 * the rest until used == n. The line stays valid until the next feed call.
 * Empty lines and over-long lines produce no result.
 */
const char *link_line_feed(link_line_t *l, const uint8_t *data, size_t n,
                           size_t *used);

/* Drop the partial line; call when a link opens. */
void link_line_reset(link_line_t *l);

#endif
