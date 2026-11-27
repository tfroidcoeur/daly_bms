/*
 * Cooler UI as instances: two gauges side by side on one display, each sized
 * from its own 720 x 720 parent, keep separate state. A dummy display: buffers
 * but no output.
 */
#include <stdio.h>
#include <string.h>

#include "esp32kit/check.h"
#include "ui_cooler.h"
#include "ui_parts.h"   /* the overlay root, for the alarm case */

int g_fail, g_checks;

#define DISP_W 1440
#define DISP_H 720
#define BUF_ROWS 40

static uint8_t g_buf[DISP_W * BUF_ROWS * 2];

static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px)
{
    (void)area;
    (void)px;
    lv_display_flush_ready(d);
}

static lv_obj_t *box(lv_obj_t *screen, int32_t x)
{
    lv_obj_t *o = lv_obj_create(screen);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, 720, 720);
    lv_obj_set_pos(o, x, 0);
    return o;
}

static ui_model_t model(const cooler_cfg_t *cfg, cooler_status_t *st, int16_t motor_c)
{
    memset(st, 0, sizeof *st);
    st->have_valid = true;
    st->src = SRC_OK;
    st->band = BAND_NORMAL;
    st->motor_c = motor_c;
    return (ui_model_t){ .cfg = cfg, .st = st, .alarm = NULL, .src_label = "test" };
}

static void test_two_instances_independent(void)
{
    lv_display_t *disp = lv_display_create(DISP_W, DISP_H);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, g_buf, NULL, sizeof g_buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_t *screen = lv_display_get_screen_active(disp);

    cooler_cfg_t cfg;
    cooler_cfg_defaults(&cfg);
    cooler_ui_t *a = ui_cooler_create(box(screen, 0), &cfg, "L");
    cooler_ui_t *b = ui_cooler_create(box(screen, 720), &cfg, "R");
    CHECK(a != NULL);
    CHECK(b != NULL);
    CHECK(a != b);

    cooler_status_t sa, sb;
    const ui_model_t ma = model(&cfg, &sa, 63);
    const ui_model_t mb = model(&cfg, &sb, 41);
    ui_cooler_update(a, &ma);
    ui_cooler_update(b, &mb);
    CHECK(strcmp(ui_cooler_value_text(a), "63") == 0);
    CHECK(strcmp(ui_cooler_value_text(b), "41") == 0);

    CHECK(!ui_cooler_detail_shown(a));
    CHECK(!ui_cooler_detail_shown(b));
    CHECK_EQ(ui_cooler_tap(a, &ma), UI_TAP_DETAIL);
    CHECK(ui_cooler_detail_shown(a));
    CHECK(!ui_cooler_detail_shown(b));

    ui_cooler_show_detail(b, true);
    CHECK(ui_cooler_detail_shown(a));
    CHECK(ui_cooler_detail_shown(b));
    ui_cooler_show_detail(a, false);
    CHECK(!ui_cooler_detail_shown(a));
    CHECK(ui_cooler_detail_shown(b));

    /* Both render without trouble, side by side. */
    ui_cooler_update(a, &ma);
    ui_cooler_update(b, &mb);
    lv_refr_now(disp);
    CHECK(strcmp(ui_cooler_value_text(a), "63") == 0);
    CHECK(strcmp(ui_cooler_value_text(b), "41") == 0);
}

static bool area_inside(const lv_area_t *in, const lv_area_t *out)
{
    return in->x1 >= out->x1 && in->y1 >= out->y1 && in->x2 <= out->x2 && in->y2 <= out->y2;
}

/* B (the parent at x = 720) has an alarm, A has none: only B's overlay shows,
 * and it stays inside B's box, on top of B's other children. */
static void test_alarm_overlay_per_instance(void)
{
    lv_display_t *disp = lv_display_create(DISP_W, DISP_H);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, g_buf, NULL, sizeof g_buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_t *screen = lv_display_get_screen_active(disp);

    cooler_cfg_t cfg;
    cooler_cfg_defaults(&cfg);
    lv_obj_t *pa = box(screen, 0);
    lv_obj_t *pb = box(screen, 720);
    cooler_ui_t *a = ui_cooler_create(pa, &cfg, "L");
    cooler_ui_t *b = ui_cooler_create(pb, &cfg, "R");
    CHECK(a != NULL);
    CHECK(b != NULL);

    cooler_status_t sa, sb;
    const ui_model_t ma = model(&cfg, &sa, 41);
    ui_model_t mb = model(&cfg, &sb, 41);
    sb.have_valid = false;              /* no data yet: NO DATA alarm */
    sb.src = SRC_WAITING;
    alarm_state_t al;
    alarm_state_init(&al, &cfg);
    alarm_state_update(&al, &sb, 0);
    CHECK(alarm_state_kind(&al) != ALARM_NONE);
    mb.alarm = &al;

    ui_cooler_update(a, &ma);
    ui_cooler_update(b, &mb);
    lv_refr_now(disp);
    lv_obj_update_layout(screen);

    CHECK(lv_obj_has_flag(a->alarm.root, LV_OBJ_FLAG_HIDDEN));
    CHECK(!lv_obj_has_flag(b->alarm.root, LV_OBJ_FLAG_HIDDEN));

    lv_area_t ov, box_b;
    lv_obj_get_coords(b->alarm.root, &ov);
    lv_obj_get_coords(pb, &box_b);
    CHECK_EQ(box_b.x1, 720);
    CHECK(area_inside(&ov, &box_b));
    CHECK(lv_obj_get_child(pb, -1) == b->alarm.root);
}

int main(void)
{
    lv_init();
    test_two_instances_independent();
    test_alarm_overlay_per_instance();
    printf("cooler_ui: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
