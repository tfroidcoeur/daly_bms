#include "dash_layout.h"

dash_layout_t dash_layout(int32_t w, int32_t h)
{
    int32_t side = w * 3 / 8;
    if (h < side) side = h;
    if (w - 2 * side < DASH_CENTRE_MIN_W) side = (w - DASH_CENTRE_MIN_W) / 2;
    if (side < 0) side = 0;
    const int32_t gy = (h - side) / 2;

    dash_layout_t l;
    l.left   = (dash_rect_t){ 0, gy, side, side };
    l.centre = (dash_rect_t){ side, 0, w - 2 * side, h };
    l.right  = (dash_rect_t){ w - side, gy, side, side };
    return l;
}
