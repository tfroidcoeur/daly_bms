/*
 * Flat JSON writer and reader for the serial link. One object per line, no
 * allocation, C99. The reader only looks at top-level keys; nested objects and
 * arrays are skipped (strings inside them are respected).
 */
#ifndef LINK_JSON_H
#define LINK_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *buf;
    size_t cap, len;
    bool ok;     /* false once anything did not fit */
    bool first;
} lj_writer_t;

/* Starts {"t":"<type>". buf stays NUL-terminated whenever cap > 0. */
void lj_begin(lj_writer_t *w, char *buf, size_t cap, const char *type);
void lj_int(lj_writer_t *w, const char *key, long long v);
/* Escapes " \ and newline; any other control character becomes a space. */
void lj_str(lj_writer_t *w, const char *key, const char *v);
/* Copies json verbatim (a ready-made value, e.g. the snapshot). */
void lj_raw(lj_writer_t *w, const char *key, const char *json);
/* Appends "}\n". Returns the line length, or 0 if anything overflowed. */
size_t lj_end(lj_writer_t *w);

/* Top-level lookups. False on malformed JSON, a missing key or a wrong type. */
bool lj_get_str(const char *line, const char *key, char *out, size_t n);
/* Like lj_get_str, but a value longer than n-1 is cut and ends in "..." (n >= 4). */
bool lj_get_str_trunc(const char *line, const char *key, char *out, size_t n);
bool lj_get_int(const char *line, const char *key, long long *v);
bool lj_type_is(const char *line, const char *type);

#endif
