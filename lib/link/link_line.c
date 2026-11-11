#include "link_line.h"

void link_line_init(link_line_t *l, char *buf, size_t cap)
{
    l->buf = buf;
    l->cap = cap;
    l->dropped = 0;
    link_line_reset(l);
}

void link_line_reset(link_line_t *l)
{
    l->len = 0;
    l->overflow = false;
}

const char *link_line_feed(link_line_t *l, const uint8_t *data, size_t n,
                           size_t *used)
{
    size_t i = 0;

    /* The previous line was handed out; start the next one. */
    while (i < n) {
        const uint8_t c = data[i++];

        if (c == '\n') {
            if (l->overflow) {
                l->dropped++;
                link_line_reset(l);
                continue;
            }
            if (l->len > 0 && l->buf[l->len - 1] == '\r')
                l->len--;
            if (l->len == 0)
                continue;
            l->buf[l->len] = '\0';
            l->len = 0;  /* next feed starts a fresh line */
            *used = i;
            return l->buf;
        }
        if (l->overflow)
            continue;
        if (l->len + 1 >= l->cap) {
            l->overflow = true;
            continue;
        }
        l->buf[l->len++] = (char)c;
    }
    *used = n;
    return NULL;
}
