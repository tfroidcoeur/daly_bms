#include "link_json.h"

#include <string.h>

/* ------------------------------------------------------------------ writer */

static void put(lj_writer_t *w, const char *s, size_t n)
{
    if (!w->ok)
        return;
    if (w->len + n + 1 > w->cap) {
        w->ok = false;
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
    w->buf[w->len] = '\0';
}

static void put_str(lj_writer_t *w, const char *s)
{
    put(w, "\"", 1);
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            char e[2] = { '\\', (char)c };
            put(w, e, 2);
        } else if (c == '\n') {
            put(w, "\\n", 2);
        } else if (c < 0x20 || c == 0x7f) {
            put(w, " ", 1);
        } else {
            put(w, s, 1);
        }
    }
    put(w, "\"", 1);
}

static void put_key(lj_writer_t *w, const char *key)
{
    put(w, w->first ? "" : ",", w->first ? 0 : 1);
    w->first = false;
    put_str(w, key);
    put(w, ":", 1);
}

void lj_begin(lj_writer_t *w, char *buf, size_t cap, const char *type)
{
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->ok = cap > 0;
    w->first = true;
    if (cap > 0)
        buf[0] = '\0';
    put(w, "{", 1);
    put_key(w, "t");
    put_str(w, type);
}

void lj_int(lj_writer_t *w, const char *key, long long v)
{
    char tmp[24];
    size_t i = sizeof tmp;
    unsigned long long u = v < 0 ? 0ULL - (unsigned long long)v
                                 : (unsigned long long)v;
    do {
        tmp[--i] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0)
        tmp[--i] = '-';
    put_key(w, key);
    put(w, tmp + i, sizeof tmp - i);
}

void lj_str(lj_writer_t *w, const char *key, const char *v)
{
    put_key(w, key);
    put_str(w, v);
}

void lj_raw(lj_writer_t *w, const char *key, const char *json)
{
    put_key(w, key);
    put(w, json, strlen(json));
}

size_t lj_end(lj_writer_t *w)
{
    put(w, "}\n", 2);
    return w->ok ? w->len : 0;
}

/* ------------------------------------------------------------------ reader */

typedef enum { V_STR, V_NUM, V_OTHER } vtype_t;

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

/* p is at the opening quote. Returns the char after the closing quote, or
 * NULL when unterminated. */
static const char *skip_string(const char *p)
{
    for (p++; *p; p++) {
        if (*p == '\\') {
            if (!p[1])
                return NULL;
            p++;
        } else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

/* p is at '{' or '['. Skips to after the matching close. */
static const char *skip_nested(const char *p)
{
    int depth = 0;
    while (*p) {
        if (*p == '"') {
            p = skip_string(p);
            if (!p)
                return NULL;
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if (*p == '}' || *p == ']')
            depth--;
        p++;
        if (depth == 0)
            return p;
    }
    return NULL;
}

static bool word_at(const char *p, const char *w)
{
    return strncmp(p, w, strlen(w)) == 0;
}

/* Skips one value; sets *type. NULL on malformed input. */
static const char *skip_value(const char *p, vtype_t *type)
{
    if (*p == '"') {
        *type = V_STR;
        return skip_string(p);
    }
    if (*p == '{' || *p == '[') {
        *type = V_OTHER;
        return skip_nested(p);
    }
    if (*p == '-' || (*p >= '0' && *p <= '9')) {
        *type = V_NUM;
        const char *q = p;
        while ((*q >= '0' && *q <= '9') || *q == '-' || *q == '+' ||
               *q == '.' || *q == 'e' || *q == 'E')
            q++;
        return q;
    }
    *type = V_OTHER;
    if (word_at(p, "true"))
        return p + 4;
    if (word_at(p, "false"))
        return p + 5;
    if (word_at(p, "null"))
        return p + 4;
    return NULL;
}

/* Does the quoted key at p (opening quote) equal key? Plain keys only. */
static bool key_equals(const char *p, const char *end, const char *key)
{
    const size_t n = strlen(key);
    return (size_t)(end - p) == n + 2 && strncmp(p + 1, key, n) == 0;
}

/*
 * Walks the whole top-level object, so malformed lines are rejected even when
 * the key was found. On success *val points at the value (NULL when the key is
 * absent) and *type tells its kind.
 */
static bool find(const char *line, const char *key, const char **val,
                 vtype_t *type)
{
    const char *p = skip_ws(line);
    *val = NULL;
    if (*p != '{')
        return false;
    p = skip_ws(p + 1);
    if (*p == '}')
        return true;
    for (;;) {
        if (*p != '"')
            return false;
        const char *kend = skip_string(p);
        if (!kend)
            return false;
        const bool match = key_equals(p, kend, key);
        p = skip_ws(kend);
        if (*p != ':')
            return false;
        p = skip_ws(p + 1);
        vtype_t t;
        const char *vstart = p;
        p = skip_value(p, &t);
        if (!p)
            return false;
        if (match && !*val) {
            *val = vstart;
            *type = t;
        }
        p = skip_ws(p);
        if (*p == ',') {
            p = skip_ws(p + 1);
            continue;
        }
        return *p == '}';
    }
}

static bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static bool get_str(const char *line, const char *key, char *out, size_t n, bool trunc)
{
    const char *v;
    vtype_t t = V_OTHER;
    if (!find(line, key, &v, &t) || !v || t != V_STR || n == 0)
        return false;
    size_t o = 0;
    bool cut = false;
    for (v++; *v && *v != '"'; v++) {
        char c = *v;
        if (c == '\\') {
            v++;
            switch (*v) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'u':
                c = '?';
                for (int i = 0; i < 4 && is_hex(v[1]); i++)
                    v++;
                break;
            case '\0':
                return false;
            default: c = *v; break; /* \" \\ \/ */
            }
        }
        if (o + 1 >= n) {
            if (!trunc)
                return false;
            cut = true;
            continue;
        }
        out[o++] = c;
    }
    if (*v != '"')
        return false;
    out[o] = '\0';
    if (cut && o >= 3)
        memcpy(out + o - 3, "...", 3);
    return true;
}

bool lj_get_str(const char *line, const char *key, char *out, size_t n)
{
    return get_str(line, key, out, n, false);
}

bool lj_get_str_trunc(const char *line, const char *key, char *out, size_t n)
{
    return get_str(line, key, out, n, true);
}

bool lj_get_int(const char *line, const char *key, long long *v)
{
    const char *p;
    vtype_t t = V_OTHER;
    if (!find(line, key, &p, &t) || !p || t != V_NUM)
        return false;
    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    }
    if (*p < '0' || *p > '9')
        return false;
    const unsigned long long limit =
        neg ? 0x8000000000000000ULL : 0x7fffffffffffffffULL;
    unsigned long long u = 0;
    for (; *p >= '0' && *p <= '9'; p++) {
        const unsigned d = (unsigned)(*p - '0');
        if (u > (limit - d) / 10)
            return false;
        u = u * 10 + d;
    }
    if (*p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')
        return false;
    *v = !neg ? (long long)u
               : u == limit ? (-0x7fffffffffffffffLL - 1) : -(long long)u;
    return true;
}

bool lj_type_is(const char *line, const char *type)
{
    char buf[32];
    return lj_get_str(line, "t", buf, sizeof buf) && strcmp(buf, type) == 0;
}
