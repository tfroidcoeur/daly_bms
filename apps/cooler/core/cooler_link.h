/* Cooling-node link messages: cool (status) and cfg. See docs/dash/link-protocol.md. */
#ifndef COOLER_LINK_H
#define COOLER_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cooler.h"

/* Each encoder returns the line length (with the trailing \n), or 0 if it did not fit. */
size_t cooler_link_encode_status(const cooler_status_t *st, uint32_t seq, char *buf, size_t cap);
size_t cooler_link_encode_cfg(const cooler_cfg_t *cfg, char *buf, size_t cap);

/* pump_changed_ms and fan_changed_ms are left at 0. st/seq are unchanged on failure. */
bool cooler_link_decode_status(const char *line, cooler_status_t *st, uint32_t *seq);
/* Starts from defaults; cfg is unchanged on failure (bad value or invalid set).
 * Absent keys keep their default; unknown keys are ignored. */
bool cooler_link_decode_cfg(const char *line, cooler_cfg_t *cfg);

#endif
