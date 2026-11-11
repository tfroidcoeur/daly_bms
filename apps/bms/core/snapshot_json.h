/*
 * The bank as one JSON snapshot, for the club website.
 *
 * The format is the contract in docs/bms/remote-protocol.md: compact, keys in a
 * fixed order, integers only, null for "not reported yet". Golden outputs live
 * in docs/bms/remote/fixtures/ and the tests compare against them byte for byte.
 *
 * Writes into the caller's buffer, never allocates, never reads past what the
 * model says is valid. Every string it emits is reduced to the protocol's
 * character set ([A-Za-z0-9 .,:%/()+-], at most 64 characters): anything else
 * becomes a space, so no output ever needs escaping.
 */
#ifndef SNAPSHOT_JSON_H
#define SNAPSHOT_JSON_H

#include <stddef.h>
#include <stdint.h>

#include "bms_model.h"
#include "warnings.h"

#define SNAPSHOT_SCHEMA      1
#define SNAPSHOT_REQ_LEN     16      /* lowercase hex characters */
#define SNAPSHOT_TEXT_MAX    64

/* At most this many faults are listed per pack (lowest pos first). Any more are
 * counted in the pack's "faults_dropped" field, present only when non-zero.
 * Each listed fault is up to ~60 bytes, so the cap is what keeps the worst case
 * (three 48-cell, 16-temperature packs, WARN_MAX warnings, every fault bit set)
 * under SNAPSHOT_JSON_MAX; without it that case is ~12 KB. */
#define SNAPSHOT_FAULTS_MAX  24

/* The worst case above measures about 7.4 KB, so this leaves ~0.7 KB spare. */
#define SNAPSHOT_JSON_MAX    8192

typedef struct {
    const char *req;        /* the server's request id, SNAPSHOT_REQ_LEN hex;
                               NULL for a live snapshot ("req":null) */
    const char *fw;         /* "1.1.0" */
    uint32_t    uptime_s;
} snapshot_meta_t;

/*
 * Encode `m` and `w` into `buf`. Returns the length written, excluding the
 * NUL it always appends, or 0 if `cap` is too small (the buffer then holds an
 * empty string) or `meta->req` is neither NULL nor SNAPSHOT_REQ_LEN lowercase
 * hex.
 */
size_t snapshot_json_encode(const system_model_t *m, const warning_set_t *w,
                            const snapshot_meta_t *meta, char *buf, size_t cap);

/*
 * Copy `src` into `dst` reduced to the protocol's character set: characters
 * outside it become spaces, and the result is cut at SNAPSHOT_TEXT_MAX.
 * `dst` must hold SNAPSHOT_TEXT_MAX + 1 bytes.
 */
void snapshot_clean_text(const char *src, char dst[SNAPSHOT_TEXT_MAX + 1]);

#endif /* SNAPSHOT_JSON_H */
