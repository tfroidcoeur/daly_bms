/*
 * Detail page: thresholds, outputs, data and CAN counters on a dark round page.
 * Rows are centred so nothing reaches the corners. Text is rebuilt at most every
 * 250 ms while shown, and a label is only touched when its text changed.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_theme.h"

#define REFRESH_MS 250u

static lv_obj_t *add_label(lv_obj_t *panel, const lv_font_t *f, lv_color_t c, int32_t y)
{
    lv_obj_t *l = lv_label_create(panel);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

void page_detail_create(cooler_ui_t *ui, lv_obj_t *parent)
{
    page_detail_t *p = &ui->detail;
    const int32_t h = lv_obj_get_content_height(parent);

    p->panel = lv_obj_create(parent);
    lv_obj_set_size(p->panel, lv_obj_get_content_width(parent), h);
    lv_obj_set_pos(p->panel, 0, 0);
    lv_obj_set_style_radius(p->panel, 0, 0);
    lv_obj_set_style_border_width(p->panel, 0, 0);
    lv_obj_set_style_bg_color(p->panel, UI_COL_FACE, 0);
    lv_obj_set_style_bg_opa(p->panel, LV_OPA_COVER, 0);
    lv_obj_remove_flag(p->panel, LV_OBJ_FLAG_SCROLLABLE);

    /* Positions are pixels for a 720 high parent, scaled to the parent height. */
    static const struct { int pct; const char *hdr; } sect[] = {
        { 80, "THRESHOLDS" }, { 226, "OUTPUTS" }, { 300, "DATA" }, { 452, "CAN" },
    };
    for (size_t i = 0; i < sizeof sect / sizeof sect[0]; i++) {
        lv_obj_t *l = add_label(p->panel, &lv_font_montserrat_14, UI_COL_COOL, h * sect[i].pct / 720);
        lv_label_set_text(l, sect[i].hdr);
    }
    static const struct { int pct; int big; } pos[R_COUNT] = {
        [R_TH1] = { 102, 0 },  [R_TH2] = { 138, 0 },  [R_TH3] = { 174, 0 },
        [R_OUT] = { 244, 1 },
        [R_DATA1] = { 322, 0 }, [R_DATA2] = { 358, 0 }, [R_DATA3] = { 392, 1 },
        [R_CAN1] = { 474, 0 },  [R_CAN2] = { 510, 0 },  [R_CAN3] = { 546, 0 },
    };
    for (int i = 0; i < R_COUNT; i++) {
        p->row[i].l = add_label(p->panel, pos[i].big ? &lv_font_montserrat_24 : &lv_font_montserrat_20,
                               UI_COL_TEXT, h * pos[i].pct / 720);
        p->row[i].txt[0] = '\0';
    }
    p->have_t = false;
    p->shown = false;
    lv_obj_add_flag(p->panel, LV_OBJ_FLAG_HIDDEN);
}

void page_detail_show(cooler_ui_t *ui, bool on)
{
    page_detail_t *p = &ui->detail;
    p->shown = on;
    p->have_t = false;           /* refresh on the next update */
    if (on) {
        lv_obj_remove_flag(p->panel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(p->panel, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_row(page_detail_t *p, int i, const char *s)
{
    if (strcmp(s, p->row[i].txt) != 0) {
        snprintf(p->row[i].txt, sizeof p->row[i].txt, "%s", s);
        lv_label_set_text(p->row[i].l, p->row[i].txt);
    }
}

static void dur_text(char *out, size_t n, uint32_t ms)
{
    const unsigned long s = ms / 1000u;
    if (s >= 3600ul) {
        snprintf(out, n, "%luh %02lum", s / 3600ul, (s / 60ul) % 60ul);
    } else if (s >= 60ul) {
        snprintf(out, n, "%lum %02lus", s / 60ul, s % 60ul);
    } else {
        snprintf(out, n, "%lus", s);
    }
}

static void age_text(char *out, size_t n, uint32_t ms)
{
    if (ms == UINT32_MAX) {
        snprintf(out, n, "never");
    } else {
        snprintf(out, n, "%lu.%01lu s", (unsigned long)(ms / 1000u),
                 (unsigned long)((ms % 1000u) / 100u));
    }
}

static const char *src_text(cooler_src_t s)
{
    switch (s) {
    case SRC_OK:          return "OK";
    case SRC_WAITING:     return "WAITING";
    case SRC_STALE:       return "STALE";
    case SRC_FAULT:       return "FAULT";
    case SRC_BUS_OFF:     return "BUS OFF";
    case SRC_CFG_INVALID: return "CFG INVALID";
    }
    return "?";
}

static const char *band_text(cooler_band_t b)
{
    switch (b) {
    case BAND_COOL:    return "COOL";
    case BAND_NORMAL:  return "NORMAL";
    case BAND_HOT:     return "HOT";
    case BAND_TOO_HOT: return "TOO HOT";
    }
    return "?";
}

void page_detail_update(cooler_ui_t *ui, const ui_model_t *m)
{
    page_detail_t *p = &ui->detail;
    if (!p->shown) {
        return;
    }
    if (p->have_t && (uint32_t)(m->now_ms - p->last_ms) < REFRESH_MS) {
        return;
    }
    p->have_t = true;
    p->last_ms = m->now_ms;

    const cooler_cfg_t *c = m->cfg;
    const cooler_status_t *st = m->st;
    char b[96], t1[24], t2[24], rate[24];

    snprintf(b, sizeof b, "cool <%d   hot >=%d   too hot >=%d", c->cool_max, c->hot_min,
             c->too_hot_min);
    set_row(p, R_TH1, b);
    snprintf(b, sizeof b, "pump on %d / off %d   fan on %d / off %d", c->pump_on, c->pump_off,
             c->fan_on, c->fan_off);
    set_row(p, R_TH2, b);
    snprintf(b, sizeof b, "stale %lu ms   gauge max %d", (unsigned long)c->stale_ms, c->gauge_max);
    set_row(p, R_TH3, b);

    dur_text(t1, sizeof t1, m->now_ms - st->pump_changed_ms);
    dur_text(t2, sizeof t2, m->now_ms - st->fan_changed_ms);
    snprintf(b, sizeof b, "pump %s %s   fan %s %s", st->pump_on ? "ON" : "OFF", t1,
             st->fan_on ? "ON" : "OFF", t2);
    set_row(p, R_OUT, b);

    age_text(t1, sizeof t1, st->sample_age_ms);
    snprintf(b, sizeof b, "frame %s ago   samples %lu", t1, (unsigned long)st->sample_count);
    set_row(p, R_DATA1, b);
    if (st->have_valid) {
        snprintf(b, sizeof b, "min %d \xC2\xB0" "C   max %d \xC2\xB0" "C", st->min_c, st->max_c);
    } else {
        snprintf(b, sizeof b, "min -   max -");
    }
    set_row(p, R_DATA2, b);
    if (st->have_valid) {
        age_text(t2, sizeof t2, st->valid_age_ms);
        snprintf(b, sizeof b, "motor %d \xC2\xB0" "C (%s)  %s  %s", st->motor_c, t2,
                 src_text(st->src), band_text(st->band));
    } else {
        snprintf(b, sizeof b, "motor -  %s  %s", src_text(st->src), band_text(st->band));
    }
    set_row(p, R_DATA3, b);

    snprintf(b, sizeof b, "rx %lu   overruns %lu   errors %lu", (unsigned long)m->can.rx_frames,
             (unsigned long)m->can.rx_overruns, (unsigned long)m->can.bus_errors);
    set_row(p, R_CAN1, b);
    snprintf(b, sizeof b, "tec %u   rec %u   bus-off %s", (unsigned)m->can.tec,
             (unsigned)m->can.rec, m->can.bus_off ? "YES" : "no");
    set_row(p, R_CAN2, b);
    if (m->bitrate != 0) {
        snprintf(rate, sizeof rate, "%lu kbit/s", (unsigned long)(m->bitrate / 1000u));
    } else {
        snprintf(rate, sizeof rate, "%s", c->can_bitrate == 0 ? "auto (probing)" : "n/a");
    }
    snprintf(b, sizeof b, "bitrate %s   COB-ID 0x%lX", rate, (unsigned long)c->cob_id);
    set_row(p, R_CAN3, b);
}
