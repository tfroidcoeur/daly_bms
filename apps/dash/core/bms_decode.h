/*
 * CM5 side: turn a BMS snapshot (schema 1) back into a system_model_t.
 *
 * On success both functions reset `m` with bms_model_init and fill it; on
 * failure `m` is untouched. Offline packs get online = false and nothing else.
 * last_seen_ms stays 0: the CM5 tracks freshness per link.
 *
 * The snapshot carries no per-pack charger_present or cell/temperature index,
 * so charger_present is set on every online pack when bank.charger is true,
 * and the min/max indexes stay 0. warnings[] is NOT decoded: the model carries
 * everything warnings_evaluate needs, and the fixture round trip proves the
 * recomputed list matches byte for byte.
 *
 * alarms[] is rebuilt from the faults the snapshot lists, which is at most
 * SNAPSHOT_FAULTS_MAX per pack, lowest pos first. Higher-pos bits dropped by
 * the encoder ("faults_dropped", ignored here) are lost on the CM5; the
 * bms_fault warning still fires because the pack has faults.
 */
#ifndef BMS_DECODE_H
#define BMS_DECODE_H

#include <stdbool.h>
#include <stdint.h>

#include "bms_model.h"

/* `json` is the bare snapshot object. */
bool bms_decode_snapshot(const char *json, system_model_t *m, uint32_t *uptime_s);

/* `line` is a whole {"t":"bms",...} message. */
bool bms_decode_line(const char *line, system_model_t *m, uint32_t *seq);

#endif /* BMS_DECODE_H */
