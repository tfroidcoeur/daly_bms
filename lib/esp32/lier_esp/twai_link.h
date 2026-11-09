/*
 * CAN link on an ESP32 TWAI controller: the ESP-IDF implementation of
 * can/can_link.h, the counterpart of lib/host/can_socketcan.
 *
 * Built on the legacy driver's handle API (twai_driver_install_v2 and
 * friends), which drives the S3's one controller and each of the P4's three.
 * One link per controller; links live in a static table, so opening and
 * closing allocate nothing.
 *
 * Threading: no locks. A link is owned by one task. open, close and
 * set_bitrate must not run concurrently with each other or with send, recv,
 * get_stats, recover or tx_pending on the same link; the reserve check in
 * open assumes a single caller per controller. The BMS keeps its old pattern
 * (one CAN task, plus unlocked calls from the remote task) unchanged.
 */
#ifndef LIER_TWAI_LINK_H
#define LIER_TWAI_LINK_H

#include <stdbool.h>
#include <stdint.h>

#include "can_link.h"

typedef struct {
    int      tx_gpio, rx_gpio;   /* TX must be a valid output even listen-only */
    uint32_t bitrate;            /* 125000, 250000, 500000 or 1000000 */
    bool     listen_only;        /* never ACKs, never transmits; open forces
                                    tx_queue_len to 0 */
    const can_link_filter_t *filter;   /* NULL = accept all; copied at open */
    int      controller;         /* 0 .. SOC_TWAI_CONTROLLER_NUM - 1 */
    uint32_t rx_queue_len, tx_queue_len;
} twai_link_config_t;

/*
 * Install and start the driver. False (logged) for an unsupported bit rate,
 * a controller already open or out of range, or a driver error; *out is then
 * NULL.
 *
 * The filter goes into the hardware acceptance filter (single-filter mode),
 * which cannot tell a standard frame from an extended one; can_link_recv()
 * skips whatever the hardware lets through that the filter does not match.
 */
bool twai_link_open(can_link_t **out, const twai_link_config_t *cfg);

/*
 * Stop and uninstall; true once the controller is free again. NULL is a no-op
 * that returns true. The driver only uninstalls when stopped or bus-off, so
 * this fails during bus-off recovery (recovering state): the link then stays
 * open and up, and can_link_recover() completes the recovery as usual. Retry
 * the close afterwards.
 */
bool twai_link_close(can_link_t *l);

/*
 * Reinstall at another bit rate with otherwise the same configuration.
 * Whatever is queued either way is lost. False and nothing changed for an
 * unopened link (NULL or closed), an unsupported rate, or a link that cannot
 * be uninstalled right now (bus-off recovery in progress; it keeps running at
 * the old rate). A failure to reinstall leaves the link open but down: sends
 * fail and receives return nothing until a call succeeds or the link is
 * closed.
 */
bool twai_link_set_bitrate(can_link_t *l, uint32_t bitrate);

/* Frames queued or still being transmitted; 0 when the link is down. */
uint32_t twai_link_tx_pending(can_link_t *l);

/*
 * In this implementation:
 *
 *   can_link_send()      never waits; false if the transmit queue is full or
 *                        the controller is not running.
 *   can_link_recv()      never waits; skips remote (RTR) frames and frames
 *                        the filter rejects, at most rx_queue_len (min 1) of
 *                        them per call, then reports false as if empty.
 *   can_link_get_stats() tx_failed, rx_overruns, bus_errors, tec and rec are
 *                        the driver's own counts (tx_failed_count,
 *                        rx_missed_count, bus_error_count, the two error
 *                        counters); rx_frames and tx_frames are counted here.
 *                        rx_overruns is rx_missed_count only (frames lost to
 *                        a full receive queue), not the hardware FIFO's
 *                        rx_overrun_count.
 *                        `bus_off` is set both in bus-off and in the stopped
 *                        state that recovery leaves behind: either way
 *                        can_link_recover() is due. All zero while down.
 *   can_link_recover()   one step per call, never blocking: bus-off ->
 *                        initiate recovery (128 bus-free occurrences, done in
 *                        the background) -> stopped -> start. Call it
 *                        repeatedly while `bus_off` is reported. False while
 *                        the link is down, or when a driver call fails.
 */

#endif /* LIER_TWAI_LINK_H */
