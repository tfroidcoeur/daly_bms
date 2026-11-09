/* Decoder for the Sevcon Gen4 TPDO2 frame that carries the motor temperature. */
#ifndef SEVCON_TPDO_H
#define SEVCON_TPDO_H

#include <stdbool.h>
#include <stdint.h>

#include "can_link.h"

typedef struct {
    uint32_t cob_id;
    int8_t   temp_offset;       /* byte offset of the int16 LE motor temp, default 0 */
    int8_t   heatsink_offset;   /* byte offset of the int8 heatsink degC, default 2; -1 = absent */
} sevcon_tpdo_cfg_t;

typedef struct {
    int16_t motor_c;
    bool    has_heatsink;
    int8_t  heatsink_c;
} sevcon_sample_t;

/*
 * False when the frame is not the configured TPDO: other id, extended, or a DLC
 * too short for the configured offsets (the heatsink byte included when enabled).
 */
bool sevcon_tpdo_decode(const can_frame_t *f, const sevcon_tpdo_cfg_t *cfg,
                        sevcon_sample_t *out);

#endif /* SEVCON_TPDO_H */
