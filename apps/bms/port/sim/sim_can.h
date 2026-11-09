/*
 * BMS-side glue over lib/host's generic CAN link: the Daly receive filter and
 * adapters from the poller's frame type.
 */
#ifndef SIM_CAN_H
#define SIM_CAN_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "can_socketcan.h"
#include "poller.h"

/*
 * Only accept BMS responses: priority 0x18 (bits 24-28) and destination 0x40
 * (bits 8-15). The command byte (bits 16-23) and the source address (bits 0-7)
 * must stay unmasked - they are exactly what varies.
 */
static const can_link_filter_t BMS_DALY_FILTER = {
    .id   = (0x18u << 24) | (0x40u << 8),
    .mask = 0x1F00FF00u,
    .ext  = true,
};

static inline bool bms_can_send(can_link_t *l, const can_frame_out_t *tx)
{
    can_frame_t f;
    memset(&f, 0, sizeof f);
    f.id  = tx->id;
    f.ext = tx->ext;
    f.len = tx->len;
    memcpy(f.data, tx->data, 8);
    return can_link_send(l, &f);
}

/*
 * Receive one extended frame. Standard-ID frames are skipped rather than
 * reported as an empty queue, so a stray one cannot cut a caller's drain loop
 * short.
 */
static inline bool bms_can_recv_ext(can_link_t *l, uint32_t *ext_id,
                                    uint8_t *data, uint8_t *len)
{
    can_frame_t f;
    while (can_link_recv(l, &f)) {
        if (f.ext) {
            *ext_id = f.id;
            memcpy(data, f.data, 8);
            *len = f.len;
            return true;
        }
    }
    return false;
}

#endif /* SIM_CAN_H */
