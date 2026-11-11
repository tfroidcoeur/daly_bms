#include "link_tx.h"

#include <string.h>

void link_tx_init(link_tx_t *t, link_write_fn w, void *user)
{
    t->write = w;
    t->user = user;
    t->len = t->off = 0;
    t->dropped = 0;
    t->resync = false;
}

void link_tx_poll(link_tx_t *t)
{
    while (t->off < t->len) {
        const int n = t->write ? t->write(t->user, t->tail + t->off, t->len - t->off) : -1;
        if (n < 0) {
            t->len = t->off = 0;     /* error: nobody attached, discard */
            t->resync = true;        /* the head of that line is already out */
            return;
        }
        if (n == 0) {
            return;
        }
        t->off += (size_t)n;
    }
    t->len = t->off = 0;
}

bool link_tx_send(link_tx_t *t, const char *line, size_t len)
{
    if (len == 0) {
        return true;
    }
    link_tx_poll(t);
    if (len > sizeof t->tail || t->off < t->len) {
        t->dropped++;
        return false;
    }
    if (t->resync) {
        /* End the broken line so the receiver loses only that one. */
        if ((t->write ? t->write(t->user, "\n", 1) : -1) != 1) {
            t->dropped++;
            return false;
        }
        t->resync = false;
    }
    const int n = t->write ? t->write(t->user, line, len) : -1;
    if (n < 0) {
        t->dropped++;
        return false;
    }
    if ((size_t)n < len) {
        memcpy(t->tail, line + n, len - (size_t)n);
        t->len = len - (size_t)n;
        t->off = 0;
    }
    return true;
}
