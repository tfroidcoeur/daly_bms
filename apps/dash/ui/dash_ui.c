/*
 * The dashboard screen. See dash_ui.h.
 */
#include "dash_ui.h"

#include <string.h>

#include "bms_centre.h"
#include "dash_layout.h"
#include "ui_cooler.h"
#include "ui_theme.h"

static struct {
    lv_obj_t *zone[DASH_ZONE_COUNT];
    cooler_ui_t *cool[2];
    bms_centre_t *centre;
    void (*on_input)(dash_input_t in, void *ctx);
    void *ctx;
} g;

static const char *const k_side_label[2] = { "L", "R" };
static const char *const k_link_label[2] = { "LINK L", "LINK R" };
static const dash_link_id_t k_link[2] = { DASH_LINK_COOL_L, DASH_LINK_COOL_R };

static void emit(dash_input_t in)
{
    if (g.on_input != NULL) {
        g.on_input(in, g.ctx);
    }
}

static void centre_event_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_SHORT_CLICKED) {
        emit(DASH_IN_TAP_CENTRE);
    } else if (code == LV_EVENT_LONG_PRESSED) {
        emit(DASH_IN_LONG_CENTRE);
    }
}

static void side_event_cb(lv_event_t *e)
{
    const lv_obj_t *zone = lv_event_get_current_target(e);
    const bool left = zone == g.zone[DASH_ZONE_LEFT];
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
        emit(left ? DASH_IN_LONG_LEFT : DASH_IN_LONG_RIGHT);
    } else {
        emit(left ? DASH_IN_TAP_LEFT : DASH_IN_TAP_RIGHT);
    }
}

/* Every descendant hands its events on, so a touch anywhere in a zone is the zone's. */
static void bubble_all(lv_obj_t *o)
{
    const uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(o, (int32_t)i);
        lv_obj_add_flag(c, LV_OBJ_FLAG_EVENT_BUBBLE);
        bubble_all(c);
    }
}

static lv_obj_t *zone_create(lv_obj_t *screen, const dash_rect_t *r, int32_t h)
{
    lv_obj_t *z = lv_obj_create(screen);
    lv_obj_remove_style_all(z);
    lv_obj_remove_flag(z, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(z, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(z, r->x, 0);
    lv_obj_set_size(z, r->w, h);
    return z;
}

void dash_ui_create(lv_obj_t *screen, dash_state_t *d,
                    void (*on_input)(dash_input_t in, void *ctx), void *ctx)
{
    memset(&g, 0, sizeof g);
    g.on_input = on_input;
    g.ctx = ctx;

    lv_obj_update_layout(screen);
    const int32_t w = lv_obj_get_width(screen), h = lv_obj_get_height(screen);
    const dash_layout_t l = dash_layout(w, h);
    lv_obj_set_style_bg_color(screen, UI_COL_FACE, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    g.zone[DASH_ZONE_LEFT] = zone_create(screen, &l.left, h);
    g.zone[DASH_ZONE_CENTRE] = zone_create(screen, &l.centre, h);
    g.zone[DASH_ZONE_RIGHT] = zone_create(screen, &l.right, h);

    lv_obj_t *centre = g.zone[DASH_ZONE_CENTRE];
    lv_obj_set_style_bg_color(centre, UI_COL_FACE, 0);
    lv_obj_set_style_bg_opa(centre, LV_OPA_COVER, 0);

    g.cool[0] = ui_cooler_create(g.zone[DASH_ZONE_LEFT], &d->cool[0].cfg, k_side_label[0]);
    g.cool[1] = ui_cooler_create(g.zone[DASH_ZONE_RIGHT], &d->cool[1].cfg, k_side_label[1]);
    g.centre = bms_centre_create(centre);

    for (int z = 0; z < DASH_ZONE_COUNT; z++) {
        bubble_all(g.zone[z]);
    }
    lv_obj_add_event_cb(centre, centre_event_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(centre, centre_event_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(g.zone[DASH_ZONE_LEFT], side_event_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(g.zone[DASH_ZONE_RIGHT], side_event_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(g.zone[DASH_ZONE_LEFT], side_event_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(g.zone[DASH_ZONE_RIGHT], side_event_cb, LV_EVENT_LONG_PRESSED, NULL);

    for (lv_indev_t *in = lv_indev_get_next(NULL); in != NULL; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) {
            lv_indev_set_long_press_time(in, DASH_LONG_PRESS_MS);
        }
    }
}

void dash_ui_update(const dash_state_t *d, uint32_t now_ms)
{
    for (int i = 0; i < 2; i++) {
        if (g.cool[i] == NULL) {
            continue;
        }
        const ui_model_t m = {
            .cfg = &d->cool[i].cfg,
            .st = dash_cool_status(d, i),
            .alarm = &d->cool[i].alarm,
            .bitrate = d->cool[i].cfg.can_bitrate,
            .src_label = d->link[k_link[i]].bad_version ? "LINK VERSION" : k_link_label[i],
            .now_ms = now_ms,
            .outputs_unknown = !d->cool[i].outputs_known,
        };
        ui_cooler_update(g.cool[i], &m);
        ui_cooler_show_detail(g.cool[i], d->cool[i].detail);
    }
    if (g.centre != NULL) {
        bms_centre_update(g.centre, d, now_ms);
    }
}

const char *dash_ui_centre_title(void)
{
    return g.centre != NULL ? bms_centre_title(g.centre) : "";
}

lv_obj_t *dash_ui_zone(dash_zone_t z)
{
    return z < DASH_ZONE_COUNT ? g.zone[z] : NULL;
}
