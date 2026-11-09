#include "cooler_cfg_text.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LINE_MAX_LEN 63
#define TOK_MAX_LEN  23
#define ESC_MAX      72
#define FP_KEY       "defaults"

static void crc_add(uint32_t *crc, const char *s)
{
    for (; *s; s++) {
        *crc ^= (unsigned char)*s;
        for (int i = 0; i < 8; i++) {
            *crc = (*crc >> 1) ^ (0xEDB88320u & (0u - (*crc & 1u)));
        }
    }
}

static void fp_cb(const char *key, const char *val, void *ctx)
{
    uint32_t *crc = ctx;
    crc_add(crc, key);
    crc_add(crc, "=");
    crc_add(crc, val);
    crc_add(crc, "\n");
}

/* Fingerprint of the formatted default set, as 8 hex digits in out[9]. */
static void fingerprint(char out[9])
{
    cooler_cfg_t def;
    uint32_t crc = 0xFFFFFFFFu;
    cooler_cfg_defaults(&def);
    cooler_cfg_foreach(&def, fp_cb, &crc);
    snprintf(out, 9, "%08x", (unsigned)~crc);
}

typedef struct {
    char        *buf;
    size_t       n, len;
    bool         ok;
    cooler_cfg_t def;
    char         fp[9];
} fmt_t;

static void fmt_add(fmt_t *f, const char *key, const char *val)
{
    const size_t kl = strlen(key), vl = strlen(val);
    if (f->len + kl + vl + 2 >= f->n) {          /* "k=v\n" plus the terminator */
        f->ok = false;
        return;
    }
    memcpy(f->buf + f->len, key, kl);
    f->len += kl;
    f->buf[f->len++] = '=';
    memcpy(f->buf + f->len, val, vl);
    f->len += vl;
    f->buf[f->len++] = '\n';
    f->buf[f->len] = '\0';
}

static void fmt_cb(const char *key, const char *val, void *ctx)
{
    fmt_t *f = ctx;
    char dv[24];
    if (!f->ok) {
        return;
    }
    if (cooler_cfg_format(&f->def, key, dv, sizeof dv) && strcmp(dv, val) == 0) {
        return;
    }
    if (f->len == 0) {                           /* first difference: fingerprint first */
        fmt_add(f, FP_KEY, f->fp);
        if (!f->ok) {
            return;
        }
    }
    fmt_add(f, key, val);
}

bool cooler_cfg_text_format(const cooler_cfg_t *cfg, char *buf, size_t n)
{
    if (!cfg || !buf || n == 0) {
        return false;
    }
    fmt_t f = { buf, n, 0, true, {0}, {0} };
    buf[0] = '\0';
    cooler_cfg_defaults(&f.def);
    fingerprint(f.fp);
    cooler_cfg_foreach(cfg, fmt_cb, &f);
    return f.ok;
}

/* Copy up to len bytes of s to out, non-printable ones as \xNN, cut with "...". */
static void escape(const char *s, size_t len, char out[ESC_MAX])
{
    static const char HEX[] = "0123456789abcdef";
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)s[i];
        const size_t need = (c >= 0x20 && c < 0x7F) ? 1 : 4;
        if (o + need > ESC_MAX - 4) {            /* leave room for "..." and the NUL */
            memcpy(out + o, "...", 3);
            o += 3;
            break;
        }
        if (need == 1) {
            out[o++] = (char)c;
        } else {
            out[o++] = '\\';
            out[o++] = 'x';
            out[o++] = HEX[c >> 4];
            out[o++] = HEX[c & 15];
        }
    }
    out[o] = '\0';
}

static void report(cooler_cfg_skip_fn skip, void *ctx, const char *line, size_t len,
                   const char *why)
{
    if (skip) {
        char esc[ESC_MAX];
        escape(line, len, esc);
        skip(esc, why, ctx);
    }
}

/* Trim spaces and tabs at both ends. */
static void trim(const char **p, size_t *len)
{
    while (*len > 0 && (**p == ' ' || **p == '\t')) {
        (*p)++;
        (*len)--;
    }
    while (*len > 0 && ((*p)[*len - 1] == ' ' || (*p)[*len - 1] == '\t')) {
        (*len)--;
    }
}

static bool is_known(const char *key)
{
    char tmp[24];
    cooler_cfg_t c;
    cooler_cfg_defaults(&c);
    return cooler_cfg_format(&c, key, tmp, sizeof tmp);
}

static cfg_load_result_t rejected(cooler_cfg_t *out, unsigned skipped, bool changed,
                                  const char *key, const char *why)
{
    cfg_load_result_t r = { CFG_LOAD_REJECTED, skipped, changed, false, {0} };
    cooler_cfg_defaults(out);
    if (key) {
        snprintf(r.reason, sizeof r.reason, "%.20s: %.24s", key, why);
    } else {
        snprintf(r.reason, sizeof r.reason, "%.47s", why);
    }
    return r;
}

cfg_load_result_t cooler_cfg_text_parse(cooler_cfg_t *out, const char *text,
                                        cooler_cfg_skip_fn skip, void *ctx)
{
    cfg_load_result_t res = { CFG_LOAD_OK, 0, false, false, {0} };
    cooler_cfg_t work;
    cooler_cfg_defaults(&work);
    const bool defaults_ok = cooler_cfg_validate(&work) == NULL;
    unsigned applied = 0;
    bool fp_seen = false;

    while (text && *text) {
        const char *line = text;
        const char *nl = strchr(text, '\n');
        size_t len = nl ? (size_t)(nl - text) : strlen(text);
        text += len + (nl ? 1 : 0);

        if (len > 0 && line[len - 1] == '\r') {
            len--;
        }
        if (len == 0) {
            continue;
        }
        if (len > LINE_MAX_LEN) {
            res.skipped++;
            report(skip, ctx, line, LINE_MAX_LEN, "line too long");
            continue;
        }
        const char *eq = memchr(line, '=', len);
        if (!eq || eq == line) {
            res.skipped++;
            report(skip, ctx, line, len, "not key=value");
            continue;
        }
        const char *k = line, *v = eq + 1;
        size_t kl = (size_t)(eq - line), vl = len - kl - 1;
        trim(&k, &kl);
        trim(&v, &vl);
        if (kl == 0 || kl > TOK_MAX_LEN) {
            res.skipped++;
            report(skip, ctx, line, len, "bad key");
            continue;
        }
        char key[TOK_MAX_LEN + 1], val[TOK_MAX_LEN + 1];
        memcpy(key, k, kl);
        key[kl] = '\0';
        if (vl > TOK_MAX_LEN) {                   /* fits no key's value */
            if (strcmp(key, FP_KEY) == 0) {
                res.defaults_changed = true;
                fp_seen = true;
            } else if (!is_known(key)) {
                res.skipped++;
                report(skip, ctx, line, len, "unknown key");
            } else {
                report(skip, ctx, line, len, "value too long");
                return rejected(out, res.skipped, res.defaults_changed, key,
                                "value too long");
            }
            continue;
        }
        memcpy(val, v, vl);
        val[vl] = '\0';

        if (strcmp(key, FP_KEY) == 0) {
            char fp[9];
            fingerprint(fp);
            res.defaults_changed = strcmp(fp, val) != 0;
            fp_seen = true;
            continue;
        }
        const char *err = NULL;
        if (!is_known(key)) {
            res.skipped++;
            report(skip, ctx, line, len, "unknown key");
            continue;
        }
        if (!cooler_cfg_put(&work, key, val, &err)) {
            report(skip, ctx, line, len, err);
            return rejected(out, res.skipped, res.defaults_changed, key, err);
        }
        applied++;
    }

    const char *why = cooler_cfg_validate(&work);
    if (why) {
        if (applied == 0) {
            why = "defaults invalid";             /* nothing stored changed them */
        } else if (!defaults_ok) {
            why = "stored+defaults invalid";
        }
        return rejected(out, res.skipped, res.defaults_changed, NULL, why);
    }
    if (applied > 0 && !fp_seen) {
        res.defaults_changed = true;              /* cannot tell what it was saved against */
    }
    *out = work;
    return res;
}

void cooler_cfg_load_finish(cfg_load_result_t *r, const cooler_cfg_t *cfg)
{
    if (r->kind == CFG_LOAD_OK || cooler_cfg_validate(cfg) == NULL) {
        return;
    }
    r->defaults_invalid = true;
    if (r->kind == CFG_LOAD_NONE) {
        snprintf(r->reason, sizeof r->reason, "defaults invalid");
    }
}
