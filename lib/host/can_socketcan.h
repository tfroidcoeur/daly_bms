/*
 * SocketCAN implementation of can/can_link.h for the host simulators.
 */
#ifndef CAN_SOCKETCAN_H
#define CAN_SOCKETCAN_H

#include <stdbool.h>
#include <stdint.h>

#include "can_link.h"

struct can_link {
    int              fd;
    can_link_stats_t stats;
};

/*
 * Open `ifname` (e.g. "vcan0") non-blocking. Returns false and prints why.
 *
 * `filter` installs a kernel receive filter; NULL accepts every frame, which is
 * what diagnostics want: a peer answering with an identifier we did not predict
 * is invisible through a filter, and invisible looks exactly like silence.
 */
bool can_socketcan_open(can_link_t *l, const char *ifname,
                        const can_link_filter_t *filter);
void can_socketcan_close(can_link_t *l);

/* Milliseconds since the first call. Monotonic. */
uint32_t host_millis(void);

#endif /* CAN_SOCKETCAN_H */
