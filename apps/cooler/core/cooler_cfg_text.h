/*
 * The configuration as text, one "key=value" per line, for persistent storage.
 * Platform-free. Only keys that differ from the build defaults are written, so a
 * later change of a default still reaches every key the user never touched.
 * The first line is "defaults=<crc32 hex>", a fingerprint of the default set the
 * text was written against.
 */
#ifndef COOLER_CFG_TEXT_H
#define COOLER_CFG_TEXT_H

#include <stdbool.h>
#include <stddef.h>

#include "cooler_cfg.h"

/*
 * Called for every line that was not applied: the line as read (non-printable
 * bytes escaped as \xNN, cut at about 64 characters) and the reason.
 */
typedef void (*cooler_cfg_skip_fn)(const char *line, const char *why, void *ctx);

typedef enum {
    CFG_LOAD_NONE,       /* nothing stored */
    CFG_LOAD_OK,         /* the stored set was applied */
    CFG_LOAD_REJECTED,   /* the stored set was not usable; the defaults are in use */
    CFG_LOAD_ERROR       /* the storage could not be read; reason names the error */
} cfg_load_kind_t;

typedef struct {
    cfg_load_kind_t kind;
    unsigned        skipped;            /* lines ignored: unknown, malformed, too long */
    bool            defaults_changed;   /* firmware defaults differ from those at save */
    bool            defaults_invalid;   /* set by cooler_cfg_load_finish: the defaults in use fail validation */
    char            reason[48];         /* REJECTED / ERROR: why; NONE: "defaults invalid" */
} cfg_load_result_t;

/*
 * Write "defaults=<crc>\n" and the keys that differ from the defaults as
 * "key=value\n" lines into buf (always terminated; empty when nothing differs).
 * False when buf is too small.
 */
bool cooler_cfg_text_format(const cooler_cfg_t *cfg, char *buf, size_t n);

/*
 * All or nothing. Starts from the defaults, applies every line of `text` with
 * cooler_cfg_put (last duplicate wins), then validates once. Valid: *out is the
 * result, kind OK. Otherwise *out is the defaults, kind REJECTED with the reason
 * (a bad value of a known key, or the merged set failing validation; "stored+
 * defaults invalid" when the defaults are invalid too). Unknown keys, malformed
 * and overlong (> 63 chars) lines are counted, reported to `skip` (may be NULL)
 * and ignored: a line over 63 characters is skipped whole, but a known key whose
 * value is over 23 characters rejects the set. Stored text with applied values
 * and no "defaults=" line counts as defaults_changed. Keys and values are trimmed of spaces and tabs; "key=" has an empty
 * value and is a bad value. The key "defaults" is reserved. NULL or empty text
 * gives the defaults (OK, or REJECTED "defaults invalid"). Stack use is small and
 * fixed, whatever the text.
 */
cfg_load_result_t cooler_cfg_text_parse(cooler_cfg_t *out, const char *text,
                                        cooler_cfg_skip_fn skip, void *ctx);

/*
 * Call after loading with the config in use: when the load did not succeed (that
 * config is the defaults) and the defaults fail validation, sets defaults_invalid,
 * and for kind NONE sets reason "defaults invalid". An existing reason is kept.
 */
void cooler_cfg_load_finish(cfg_load_result_t *r, const cooler_cfg_t *cfg);

#endif /* COOLER_CFG_TEXT_H */
