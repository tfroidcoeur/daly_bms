/* Shared palette of the cooler UI: neon-style saturated colours on a near-black face. */
#ifndef UI_THEME_H
#define UI_THEME_H

#include "lvgl.h"

#define UI_COL_COOL       lv_color_hex(0x00B4FF)
#define UI_COL_NORMAL     lv_color_hex(0x00E676)
#define UI_COL_HOT        lv_color_hex(0xFFC400)
#define UI_COL_TOO_HOT    lv_color_hex(0xFF1744)
#define UI_COL_FACE       lv_color_hex(0x0A0C10)
#define UI_COL_TRACK      lv_color_hex(0x20242C)   /* unlit part of the gauge arc */
#define UI_COL_DATA_LOST  lv_color_hex(0xFFAB00)
#define UI_COL_TEXT       lv_color_hex(0xFFFFFF)
#define UI_COL_DIM        lv_color_hex(0x8A909A)

#endif /* UI_THEME_H */
