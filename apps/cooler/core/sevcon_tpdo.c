#include "sevcon_tpdo.h"

bool sevcon_tpdo_decode(const can_frame_t *f, const sevcon_tpdo_cfg_t *cfg,
                        sevcon_sample_t *out)
{
    if (!f || !cfg || !out || f->ext || f->id != cfg->cob_id) {
        return false;
    }
    if (cfg->temp_offset < 0 || cfg->temp_offset + 2 > f->len || f->len > 8) {
        return false;
    }
    const bool hs = cfg->heatsink_offset >= 0;
    if (hs && cfg->heatsink_offset >= f->len) {
        return false;
    }

    const uint8_t *d = f->data + cfg->temp_offset;
    /* uint16 -> int16: the wire value is two's complement; the conversion of values above
     * 32767 is implementation-defined in C99 but wraps on every supported compiler. */
    out->motor_c = (int16_t)(uint16_t)((uint16_t)d[0] | (uint16_t)((uint16_t)d[1] << 8));
    out->has_heatsink = hs;
    /* same: a raw byte read as a signed temperature (two's complement) */
    out->heatsink_c = hs ? (int8_t)f->data[cfg->heatsink_offset] : 0;
    return true;
}
