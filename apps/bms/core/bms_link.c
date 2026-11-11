#include "bms_link.h"

#include "link_json.h"

size_t bms_link_encode(const system_model_t *m, const warning_set_t *w,
                       const snapshot_meta_t *meta, uint32_t seq,
                       char *buf, size_t cap)
{
    char snap[SNAPSHOT_JSON_MAX];
    lj_writer_t lw;

    if (snapshot_json_encode(m, w, meta, snap, sizeof snap) == 0) {
        return 0;
    }
    lj_begin(&lw, buf, cap, "bms");
    lj_int(&lw, "seq", (long long)seq);
    lj_raw(&lw, "s", snap);
    return lj_end(&lw);
}
