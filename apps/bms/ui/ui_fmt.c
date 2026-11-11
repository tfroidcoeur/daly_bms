/*
 * Fixed-point number formatting for the UI. Kept apart from ui.c so that a UI
 * without the 1-bit pages (the CM5 dashboard) can use it too.
 */
#include "ui.h"

#include <stdio.h>

void ui_fmt_volts(char *buf, size_t n, int32_t mv)
{
    const long whole = mv / 1000;
    const long frac  = ((mv < 0 ? -mv : mv) % 1000) / 10;
    /* Keep the sign visible even when the whole part rounds to zero. */
    const char *sign = (mv < 0 && whole == 0) ? "-" : "";
    snprintf(buf, n, "%s%ld.%02ld V", sign, whole, frac);
}

void ui_fmt_amps(char *buf, size_t n, int32_t ma)
{
    const long whole = ma / 1000;
    const long frac  = ((ma < 0 ? -ma : ma) % 1000) / 100;
    /* Keep the sign visible even when the whole part rounds to zero. */
    const char *sign = (ma < 0 && whole == 0) ? "-" : "";
    snprintf(buf, n, "%s%ld.%01ld A", sign, whole, frac);
}

void ui_fmt_soc(char *buf, size_t n, uint16_t pct_x10)
{
    snprintf(buf, n, "%u.%u %%", pct_x10 / 10, pct_x10 % 10);
}

void ui_fmt_watts(char *buf, size_t n, int32_t w)
{
    snprintf(buf, n, "%ld W", (long)w);
}
