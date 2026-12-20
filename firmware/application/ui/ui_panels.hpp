// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ui_painter.hpp"

namespace ui {

// Quarter-circle ends on the one-pixel terminal rules. The horizontal
// segments stop short of the verticals by three pixels.
inline void draw_rounded_frame(Painter& p, Rect r, Color c) {
    const int x = r.left(), y = r.top();
    const int w = r.width(), h = r.height();
    if (w < 7 || h < 7) return;
    for (int i = 0; i < 2; ++i) {
        const int side = i ? r.right() - 1 : x;
        const int end = i ? r.bottom() - 1 : y;
        const int step = i ? -1 : 1;
        p.draw_hline({x + 3, end}, w - 6, c);
        p.draw_vline({side, y + 3}, h - 6, c);
        p.draw_hline({x + 1, end + step}, 2, c);
        p.draw_hline({r.right() - 3, end + step}, 2, c);
        p.draw_hline({x + 1, end + step * 2}, 1, c);
        p.draw_hline({r.right() - 2, end + step * 2}, 1, c);
    }
}

void fill_except(Painter& painter, Rect area, const Rect* holes, size_t n, Color c);

// Opaque panel except for the cells painted by its own content and controls.
void paint_nx_panel(Painter& painter, Rect r, Color frame, const Rect* holes, size_t n);

}  // namespace ui
