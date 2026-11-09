/*
 * CAN link interface implemented by each platform (SocketCAN on the host,
 * TWAI on the ESP32). Opening and closing are implementation-specific; see the
 * implementation's own header.
 */
#ifndef CAN_LINK_H
#define CAN_LINK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t id;
    bool     ext;       /* 29-bit identifier; otherwise 11-bit */
    uint8_t  len;
    uint8_t  data[8];
} can_frame_t;

/* Accept a frame if (frame.id & mask) == (id & mask) and `ext` matches. */
typedef struct {
    uint32_t id;
    uint32_t mask;
    bool     ext;
} can_link_filter_t;

typedef struct {
    uint32_t rx_frames, tx_frames, tx_failed, rx_overruns, bus_errors;
    uint8_t  tec, rec;
    bool     bus_off;
} can_link_stats_t;

/* Defined by each implementation. */
typedef struct can_link can_link_t;

bool can_link_send(can_link_t *l, const can_frame_t *f);

/*
 * Non-blocking. Returns only data frames: a link never delivers RTR (remote
 * transmission request) or error frames, so can_frame_t has no field for them and
 * a decoder can treat every frame it is given as data.
 * False when no wanted frame was returned. A link may also return false after
 * skipping a bounded number of unwanted (filtered, RTR) frames, so callers simply
 * poll again.
 */
bool can_link_recv(can_link_t *l, can_frame_t *f);

void can_link_get_stats(can_link_t *l, can_link_stats_t *out);

/* Bus-off recovery. The host implementation is a no-op returning true. */
bool can_link_recover(can_link_t *l);

#endif /* CAN_LINK_H */
