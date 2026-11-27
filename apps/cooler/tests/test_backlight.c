/* backlight_policy: dim after idle, full on alarm, touch, band or output change. */
#include <stdio.h>

#include "backlight_policy.h"
#include "esp32kit/check.h"

int g_fail, g_checks;

static const backlight_cfg_t CFG = { .dim_after_ms = 600000u, .normal_pct = 80, .dim_pct = 20 };

static backlight_in_t idle_in(void)
{
    return (backlight_in_t){ .band = BAND_NORMAL };
}

static void test_dims_after_idle(void)
{
    backlight_state_t s;
    backlight_in_t in = idle_in();
    backlight_state_init(&s, &in, 1000);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 1000, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 600999, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 601000, &s), 20);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 900000, &s), 20);
}

static void test_wake_events(void)
{
    backlight_state_t s;
    backlight_in_t in = idle_in();
    backlight_state_init(&s, &in, 0);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 700000, &s), 20);

    in.touched = true;                                       /* touch */
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 700001, &s), 80);
    in.touched = false;
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 1300000, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 1300001, &s), 20);

    in.band = BAND_HOT;                                      /* band change */
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 1300002, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 1900002, &s), 20);   /* same band: idle */

    in.pump_on = true;                                       /* output change */
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 1900003, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 2500003, &s), 20);
    in.fan_on = true;
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 2500004, &s), 80);
}

static void test_alarm_forces_full(void)
{
    backlight_state_t s;
    backlight_in_t in = idle_in();
    backlight_state_init(&s, &in, 0);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 700000, &s), 20);
    in.alarm = true;
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 700001, &s), 100);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 5000000, &s), 100);   /* as long as it lasts */
    in.alarm = false;                                    /* cleared: a full idle period again */
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 5000001, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 5599999, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 5600000, &s), 20);
}

static void test_never_and_clamp(void)
{
    const backlight_cfg_t never = { .dim_after_ms = 0, .normal_pct = 60, .dim_pct = 20 };
    backlight_state_t s;
    backlight_in_t in = idle_in();
    backlight_state_init(&s, &in, 0);
    CHECK_EQ(backlight_policy(&never, &s, &in, 4000000000u, &s), 60);

    const backlight_cfg_t brighter = { .dim_after_ms = 10, .normal_pct = 30, .dim_pct = 90 };
    backlight_state_init(&s, &in, 0);
    CHECK_EQ(backlight_policy(&brighter, &s, &in, 10, &s), 30);   /* dim never brightens */
}

static void test_wrap(void)
{
    /* Start just below the uint32 wrap; stays dim across it and long after. */
    backlight_state_t s;
    backlight_in_t in = idle_in();
    backlight_state_init(&s, &in, 0xFFFFF000u);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 0xFFFFFFFFu, &s), 80);
    CHECK_EQ(backlight_policy(&CFG, &s, &in, 600000u, &s), 20);
    uint32_t now = 600000u;
    for (int i = 0; i < 6; i++) {                         /* > 49.7 days of idle in steps */
        now += 0x40000000u;
        CHECK_EQ(backlight_policy(&CFG, &s, &in, now, &s), 20);
    }
}

int main(void)
{
    test_dims_after_idle();
    test_wake_events();
    test_alarm_forces_full();
    test_never_and_clamp();
    test_wrap();
    printf("backlight: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
