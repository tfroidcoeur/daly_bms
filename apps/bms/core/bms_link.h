/*
 * The BMS node's message on the serial link: the snapshot JSON wrapped as
 *   {"t":"bms","seq":N,"s":<snapshot>}\n
 * Fire-and-forget; the caller decides when to send.
 */
#ifndef BMS_LINK_H
#define BMS_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "bms_model.h"
#include "snapshot_json.h"
#include "warnings.h"

/*
 * Returns the line length including its '\n', or 0 if it does not fit in
 * `cap` or the snapshot could not be encoded. Uses SNAPSHOT_JSON_MAX bytes of
 * stack for the snapshot.
 */
size_t bms_link_encode(const system_model_t *m, const warning_set_t *w,
                       const snapshot_meta_t *meta, uint32_t seq,
                       char *buf, size_t cap);

#endif /* BMS_LINK_H */
