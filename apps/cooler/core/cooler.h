/*
 * The cooler state machine: decides whether the pump and the fan run.
 *
 * Fail-safe is the overriding rule: whenever the temperature is missing, stale,
 * faulted or the bus is off, both outputs are ON - even against a manual OFF - except
 * during the boot grace before the first frame (cfg boot_grace_ms): there AUTO is OFF
 * (src WAITING), so a slow-starting controller does not run the pump for nothing. Only AUTO
 * is OFF: a manual ON works, a manual OFF is the same as AUTO, and bus-off or an invalid
 * config still force ON and end the grace (cleared with no sample yet, src is STALE).
 * The grace also ends at the first sample, or when it expires with no sample: then src is
 * STALE (latched, only a sample clears it), outputs are ON and the clear hold-off applies.
 * boot_grace_ms = 0 disables the grace: WAITING with both outputs ON, as before. The grace
 * never applies again once it has ended.
 * Time is passed in (now_ms, wrapping uint32); all comparisons are wrap-safe.
 *
 * Also forced ON: an invalid configuration (SRC_CFG_INVALID), the TOO_HOT band (a manual
 * OFF is cancelled there and refused), and the clear_holdoff_ms after any lost-source
 * spell, so a flapping sensor or bus cannot toggle the outputs.
 *
 * Concurrency: none. The cooler_cfg_t that cooler_t points to and the cooler_t itself
 * belong to ONE task. Console commands (cooler_cmd) change both, so they must run in that
 * task, or the caller must hold a lock that the task also takes around every call here.
 */
#ifndef COOLER_H
#define COOLER_H

#include <stdbool.h>
#include <stdint.h>

#include "cooler_cfg.h"
#include "sevcon_tpdo.h"

typedef enum { BAND_COOL, BAND_NORMAL, BAND_HOT, BAND_TOO_HOT } cooler_band_t;
typedef enum { SRC_OK, SRC_WAITING, SRC_STALE, SRC_FAULT, SRC_BUS_OFF, SRC_CFG_INVALID } cooler_src_t;
typedef enum { OVR_AUTO, OVR_ON, OVR_OFF } cooler_ovr_t;

typedef struct {
    const cooler_cfg_t *cfg;        /* read on every tick: runtime changes take effect */
    sevcon_sample_t     last;       /* last received sample, faulted or not */
    uint32_t            last_ms;
    bool                have_sample;
    bool                stale_latched; /* set by update, cleared only by cooler_on_sample */
    uint32_t            boot_ms;        /* cooler_init time */
    bool                grace_over;     /* latched: boot grace ended (or a sample was seen) */
    bool                bus_off;
    bool                recovering;     /* a non-OK spell happened: outputs ON until clean */
    bool                ok_run;         /* the source has been OK since ok_since_ms */
    uint32_t            ok_since_ms;
    sevcon_sample_t     valid;      /* last sample that was not faulted */
    uint32_t            valid_ms;
    bool                have_valid;
    /* The pump and the fan always switch together: one decision drives both relays. */
    bool                auto_on;    /* hysteresis state */
    cooler_ovr_t        ovr;
    uint32_t            ovr_ms;
    bool                out;        /* effective output, pump and fan */
    uint32_t            changed_ms;
    int16_t             min_c, max_c;
    uint32_t            samples;
    cooler_src_t        src;
    cooler_band_t       band;
} cooler_t;

typedef struct {
    cooler_src_t  src;
    cooler_band_t band;
    bool          in_grace;         /* WAITING inside the boot grace: outputs follow AUTO = OFF */
    bool          have_valid;       /* motor_c, heatsink and min/max are meaningful */
    int16_t       motor_c;          /* last non-faulted reading */
    bool          has_heatsink;
    int8_t        heatsink_c;
    bool          pump_on, fan_on;  /* always equal: they switch together */
    cooler_ovr_t  pump_ovr, fan_ovr;  /* always equal: one override for both */
    uint32_t      sample_age_ms;    /* since the last sample of any kind; UINT32_MAX if none */
    uint32_t      valid_age_ms;     /* since the last non-faulted sample; UINT32_MAX if none */
    int16_t       min_c, max_c;     /* since boot, non-faulted samples only */
    uint32_t      sample_count;     /* all received samples */
    uint32_t      pump_changed_ms, fan_changed_ms;
} cooler_status_t;

void cooler_init(cooler_t *t, const cooler_cfg_t *cfg, uint32_t now_ms);
void cooler_on_sample(cooler_t *t, const sevcon_sample_t *s, uint32_t now_ms);
void cooler_set_bus_off(cooler_t *t, bool bus_off, uint32_t now_ms);
void cooler_tick(cooler_t *t, uint32_t now_ms);
/* Manual override of the pump and the fan together. False (nothing changed) for an
 * out-of-range argument, for OVR_OFF while TOO_HOT, or for ON/OFF while the source is
 * lost (no trustworthy temperature: the mode is AUTO and the outputs are ON). */
bool cooler_set_override(cooler_t *t, cooler_ovr_t ovr, uint32_t now_ms);
void cooler_get_status(const cooler_t *t, uint32_t now_ms, cooler_status_t *out);

#endif /* COOLER_H */
