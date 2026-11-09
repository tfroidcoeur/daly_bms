/*
 * The cooler configuration in NVS (namespace "cooler", key "cfg").
 *
 * One string of "key=value\n" lines holding only the keys that differ from the
 * build defaults (see cooler_cfg_text.h). Keys equal to the default are not
 * stored, so a changed Kconfig default still reaches every untouched key; with
 * nothing to store the NVS key is erased. NVS key names are limited to 15
 * characters and clear_holdoff_ms is longer, hence one string and not one key
 * per setting. Call nvs_kv_init() first.
 */
#ifndef COOLER_SETTINGS_H
#define COOLER_SETTINGS_H

#include <stdbool.h>

#include "cooler_cfg.h"
#include "cooler_cfg_text.h"

/*
 * All or nothing: the stored text (see cooler_cfg_text_parse) is applied on top of
 * the defaults as a whole, or not at all. A rejected, unreadable or oversized
 * (> 1 KB) entry leaves the defaults and is logged and recorded, never silent.
 * Invalid built-in defaults are fixed by a stored set that makes the result valid.
 *
 * Stack (-fstack-usage, P4 RISC-V): load 16 B + load_text 96 B + parse 240 B +
 * report 112 B (the escaped line), about 470 B plus the logging call it makes for
 * a skipped line; the stored text is on the heap. save: 672 B (the 640 B text
 * buffer) + the format step 112 B, about 800 B. Every frame is under 1 KB.
 */
void cooler_settings_load(cooler_cfg_t *cfg);

/* The outcome of the last cooler_settings_load (static; valid for the life of the program). */
const cfg_load_result_t *cooler_settings_load_result(void);

/* Store cfg. Matches cooler_cmd_ctx_t.persist; `user` is unused. */
bool cooler_settings_save(const cooler_cfg_t *cfg, void *user);

#endif /* COOLER_SETTINGS_H */
