/*
 * can_source.h - the cooler's CAN input: TWAI controller 0, listen-only,
 * filtered on the configured COB-ID, at the configured or probed bit rate.
 *
 * The link belongs to the task that calls can_source_poll (app_main). The
 * console never touches it: it only changes cob_id / can_bitrate in the config
 * (under the shared lock), and the next poll notices the difference and
 * reopens the link.
 */
#pragma once

#include <stdint.h>

#include "can_link.h"
#include "cooler.h"

/*
 * Once per loop, holding the lock that guards cfg and cooler. Never blocks:
 * every driver call it makes returns at once.
 *
 *  - (re)opens the link when it is closed (retry every few seconds after a
 *    failure) or when cfg's cob_id / can_bitrate differ from the link's;
 *  - drains at most a bounded number of frames, decodes them with
 *    sevcon_tpdo and feeds cooler_on_sample;
 *  - feeds bus-off into cooler_set_bus_off and steps can_link_recover while
 *    it lasts;
 *  - with can_bitrate = auto, runs canrate_probe and retunes the link.
 *
 * With no link (open failed) nothing reaches the cooler, so after its boot
 * grace / stale timeout it forces the outputs ON and raises NO DATA.
 */
void can_source_poll(cooler_t *cooler, const cooler_cfg_t *cfg, uint32_t now_ms);

/* For the UI model: link counters (zero while down), the active bit rate
 * (0 while probing or down) and a short source label. */
void can_source_get(can_link_stats_t *stats, uint32_t *bitrate, const char **label);
