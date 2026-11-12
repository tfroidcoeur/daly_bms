#include "dash_state.h"

#include <string.h>

#include "bms_decode.h"
#include "cooler_link.h"
#include "link_json.h"
#include "link_proto.h"

static uint32_t age_of(uint32_t now, uint32_t then)
{
    const int32_t d = (int32_t)(now - then);
    return d < 0 ? 0u : (uint32_t)d;
}

static uint32_t age_add(uint32_t age, uint32_t extra)
{
    if (age == UINT32_MAX) return age;
    return age > UINT32_MAX - 1 - extra ? UINT32_MAX - 1 : age + extra;
}

static void waiting_status(cooler_status_t *s)
{
    memset(s, 0, sizeof *s);
    s->src = SRC_WAITING;
    s->band = BAND_NORMAL;
    s->sample_age_ms = UINT32_MAX;
    s->valid_age_ms = UINT32_MAX;
}

void dash_init(dash_state_t *d, uint32_t now_ms)
{
    memset(d, 0, sizeof *d);
    for (int i = 0; i < 2; i++) {
        dash_cool_t *c = &d->cool[i];
        cooler_cfg_defaults(&c->cfg);
        waiting_status(&c->st);
        c->disp = c->st;
        alarm_state_init(&c->alarm, &c->cfg);
    }
    bms_model_init(&d->bms);
    d->view = DASH_VIEW_BANK;
    d->last_input_ms = now_ms;
    d->next_cmd_id = 1;
    d->boot_ms = now_ms;
}

static void on_hello(dash_link_t *l, const char *line)
{
    long long v = 0;
    l->bad_version = !lj_get_int(line, "v", &v) || v != LINK_PROTO_VERSION;
}

void dash_on_line(dash_state_t *d, dash_link_id_t from, const char *line, uint32_t now_ms)
{
    if ((unsigned)from >= DASH_LINK_COUNT) return;
    dash_link_t *l = &d->link[from];

    l->lines++;
    l->last_rx_ms = now_ms;
    l->up = true;

    char t[16];
    if (!lj_get_str(line, "t", t, sizeof t)) {
        l->dropped++;
        return;
    }
    if (lj_type_is(line, "hello")) {
        on_hello(l, line);
        return;
    }
    if (l->bad_version) return;

    const bool bms_link = from == DASH_LINK_BMS;
    dash_cool_t *c = bms_link ? NULL : &d->cool[from == DASH_LINK_COOL_L ? 0 : 1];

    if (lj_type_is(line, "bms")) {
        uint32_t seq;
        if (!bms_link || !bms_decode_line(line, &d->bms, &seq)) {
            l->dropped++;
        } else {
            d->have_bms = true;
            d->bms_rx_ms = now_ms;
        }
    } else if (lj_type_is(line, "cool")) {
        cooler_status_t st;
        uint32_t seq;
        if (bms_link || !cooler_link_decode_status(line, &st, &seq)) {
            l->dropped++;
        } else {
            c->st = st;
            c->st_rx_ms = now_ms;
            c->have_st = true;
        }
    } else if (lj_type_is(line, "cfg")) {
        if (bms_link || !cooler_link_decode_cfg(line, &c->cfg)) l->dropped++;
        else c->have_cfg = true;
    } else if (lj_type_is(line, "rep")) {
        long long id = 0, rc = 0;
        dash_rep_t *r = &d->last_rep;
        if (lj_get_int(line, "id", &id) && lj_get_int(line, "rc", &rc)) {
            r->from = from;
            r->id = (uint32_t)id;
            r->rc = (int)rc;
            /* a text too long for the buffer is cut and ends in "..." */
            if (!lj_get_str_trunc(line, "text", r->text, sizeof r->text)) r->text[0] = '\0';
            r->seq++;
        }
    }
    /* anything else: link activity only */
}

void dash_tick(dash_state_t *d, uint32_t now_ms)
{
    for (int i = 0; i < DASH_LINK_COUNT; i++) {
        dash_link_t *l = &d->link[i];
        if (l->up && age_of(now_ms, l->last_rx_ms) >= LINK_LOST_MS) l->up = false;
    }
    if (!d->link[DASH_LINK_BMS].up || age_of(now_ms, d->bms_rx_ms) >= LINK_LOST_MS)
        d->have_bms = false;

    for (int i = 0; i < 2; i++) {
        dash_cool_t *c = &d->cool[i];
        const bool up = d->link[DASH_LINK_COOL_L + i].up;
        const uint32_t since = age_of(now_ms, c->st_rx_ms);

        if (!c->have_st) {
            /* boot grace: no alarm until the first cool line or LINK_LOST_MS */
            waiting_status(&c->disp);
            c->outputs_known = false;
            c->disp.in_grace = age_of(now_ms, d->boot_ms) < LINK_LOST_MS;
        } else {
            c->disp = c->st;
            c->disp.sample_age_ms = age_add(c->st.sample_age_ms, since);
            c->disp.valid_age_ms = age_add(c->st.valid_age_ms, since);
            c->outputs_known = up && since <= c->cfg.stale_ms;
            if (!c->outputs_known) c->disp.src = SRC_STALE;
        }
        alarm_state_update(&c->alarm, &c->disp, now_ms);
    }

    if (age_of(now_ms, d->last_input_ms) >= DASH_DETAIL_TIMEOUT_MS) {
        d->bms_detail = false;
        d->cool[0].detail = d->cool[1].detail = false;
    }
}

void dash_input(dash_state_t *d, dash_input_t in, uint32_t now_ms)
{
    d->last_input_ms = now_ms;
    switch (in) {
    case DASH_IN_TAP_CENTRE:
        d->view = (dash_view_t)((d->view + 1) % DASH_VIEW_COUNT);
        break;
    case DASH_IN_LONG_CENTRE:
        d->bms_detail = !d->bms_detail;
        break;
    case DASH_IN_TAP_LEFT:
    case DASH_IN_TAP_RIGHT: {
        dash_cool_t *c = &d->cool[in == DASH_IN_TAP_LEFT ? 0 : 1];
        if (alarm_state_kind(&c->alarm) != ALARM_NONE && !alarm_state_acked(&c->alarm))
            alarm_state_ack(&c->alarm, now_ms);
        else
            c->detail = !c->detail;
        break;
    }
    case DASH_IN_LONG_LEFT:
    case DASH_IN_LONG_RIGHT: {
        dash_cool_t *c = &d->cool[in == DASH_IN_LONG_LEFT ? 0 : 1];
        const cooler_status_t *s = &c->disp;
        const bool signal = c->outputs_known &&
                            (s->src == SRC_OK || (s->src == SRC_WAITING && s->in_grace));
        if (!signal) break;
        switch (s->pump_ovr) {
        case OVR_AUTO: c->out_cmd = "out on"; break;
        case OVR_ON:   c->out_cmd = s->band == BAND_TOO_HOT ? "out auto" : "out off"; break;
        default:       c->out_cmd = "out auto"; break;
        }
        break;
    }
    }
}

const char *dash_take_cmd(dash_state_t *d, int side)
{
    if (side != 0 && side != 1) return NULL;
    const char *cmd = d->cool[side].out_cmd;
    d->cool[side].out_cmd = NULL;
    return cmd;
}

const cooler_status_t *dash_cool_status(const dash_state_t *d, int side)
{
    return side == 0 || side == 1 ? &d->cool[side].disp : NULL;
}

size_t dash_hb_line(dash_state_t *d, char *buf, size_t cap)
{
    lj_writer_t w;
    lj_begin(&w, buf, cap, "hb");
    lj_int(&w, "seq", ++d->hb_seq);
    return lj_end(&w);
}

size_t dash_cmd_line(dash_state_t *d, const char *cmd, char *buf, size_t cap, uint32_t *id)
{
    const uint32_t n = d->next_cmd_id++;
    if (id) *id = n;
    lj_writer_t w;
    lj_begin(&w, buf, cap, "cmd");
    lj_int(&w, "id", n);
    lj_str(&w, "line", cmd);
    return lj_end(&w);
}
