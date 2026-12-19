/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2024 zxkmm
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#include "ui_painter.hpp"

#include "ui_widget.hpp"

#include "portapack.hpp"

#include <algorithm>

using namespace portapack;

namespace ui {

namespace {

void fill_box(int x, int y, int w, int h, Color c) {
    if (w > 0 && h > 0) display.fill_rectangle({x, y, w, h}, c);
}

} /* namespace */

Style Style::invert() const {
    return {
        .font = font,
        .background = foreground,
        .foreground = background};
}

int Painter::draw_char(Point p, const Style& style, char c, uint8_t zoom_level) {
    const auto glyph = style.font.glyph(c);

    display.draw_glyph(p, glyph, style.foreground, style.background, zoom_level);

    return glyph.advance().x() * zoom_level;
}

int Painter::draw_string(Point p, const Style& style, std::string_view text) {
    return draw_string(p, style.font, style.foreground, style.background, text);
}

int Painter::draw_string(
    Point p,
    const Font& font,
    Color foreground,
    Color background,
    std::string_view text) {
    bool escape = false;
    size_t width = 0;
    Color pen = foreground;

    for (auto c : text) {
        if (escape) {
            if (c < std::size(term_colors))
                pen = term_colors[(uint8_t)c];
            else
                pen = foreground;
            escape = false;
        } else {
            if (c == '\x1B') {
                escape = true;
            } else {
                const auto glyph = font.glyph(c);
                display.draw_glyph(p, glyph, pen, background);
                const auto advance = glyph.advance();
                p += advance;
                width += advance.x();
            }
        }
    }

    return width;
}

void Painter::draw_bitmap(Point p, const Bitmap& bitmap, Color foreground, Color background) {
    // If bright foreground colors on white background, darken the foreground color to improve visibility
    if ((background.v == ui::Color::white().v) && (foreground.to_greyscale() > 146))
        foreground = foreground.dark();

    display.draw_bitmap(p, bitmap.size, bitmap.data, foreground, background);
}

void Painter::draw_hline(Point p, int width, Color c) {
    display.fill_rectangle({p, {width, 1}}, c);
}

void Painter::draw_vline(Point p, int height, Color c) {
    display.fill_rectangle({p, {1, height}}, c);
}

void Painter::draw_rectangle(Rect r, Color c) {
    const int w = r.width();
    const int h = r.height();
    if (w <= 0 || h <= 0) return;
    if (h == 1) {
        draw_hline(r.location(), w, c);
        return;
    }
    if (w == 1) {
        draw_vline(r.location(), h, c);
        return;
    }
    draw_hline(r.location(), w, c);
    if (h > 2) {
        draw_vline({r.left(), r.top() + 1}, h - 2, c);
        draw_vline({r.left() + w - 1, r.top() + 1}, h - 2, c);
    }
    draw_hline({r.left(), r.top() + h - 1}, w, c);
}

void Painter::draw_frame(Rect r, Color c, bool cut_corners) {
    const int x = r.left();
    const int y = r.top();
    const int w = r.width();
    const int h = r.height();
    if (w <= 0 || h <= 0) return;

    const int k = cut_corners ? 1 : 0;
    if (h == 1) {
        fill_box(x + k, y, w - 2 * k, 1, c);
    } else if (w == 1) {
        fill_box(x, y + k, 1, h - 2 * k, c);
    } else {
        fill_box(x + k, y, w - 2 * k, 1, c);
        fill_box(x, y + 1, 1, h - 2, c);
        fill_box(x + w - 1, y + 1, 1, h - 2, c);
        fill_box(x + k, y + h - 1, w - 2 * k, 1, c);
    }
}

void Painter::draw_double_frame(Rect r, Color outer, Color inner, int gap, bool cut_corners) {
    draw_frame(r, outer, cut_corners);
    if (gap < 0 || gap >= r.width() || gap >= r.height()) return;

    const int d = 1 + gap;
    const int w = r.width() - 2 * d;
    const int h = r.height() - 2 * d;
    if (w > 0 && h > 0) draw_frame({r.left() + d, r.top() + d, w, h}, inner, cut_corners);
}

void Painter::draw_focus_bar(Rect r, Color c, int thickness) {
    fill_box(r.left(), r.top(), std::min(thickness, r.width()), r.height(), c);
}

void Painter::draw_segmented_bar(Rect r, uint32_t value, uint32_t max, Color on, Color off, Color gap, int block_w, int gap_w) {
    const int x = r.left();
    const int y = r.top();
    const int w = r.width();
    const int h = r.height();
    if (w <= 0 || h <= 0) return;

    // No usable block width: plain proportional bar.
    if (block_w <= 0) {
        block_w = 1;
        gap_w = 0;
    }
    block_w = std::min(block_w, w);
    gap_w = std::max(0, std::min(gap_w, w));

    const int n_blocks = (w - 1) / (block_w + gap_w) + 1;
    int lit = 0;
    if (max != 0) {
        if (value >= max) {
            lit = n_blocks;
        } else {
            // n_blocks <= w < 2^15, so with value <= max <= 2^16 the product stays below 2^31.
            while (max > 0x10000) {
                value >>= 1;
                max >>= 1;
            }
            lit = static_cast<int>(value * static_cast<uint32_t>(n_blocks) / max);
            if (lit >= n_blocks) lit = n_blocks - 1;
        }
    }

    if (gap_w == 0) {
        const int lit_w = std::min(lit * block_w, w);
        fill_box(x, y, lit_w, h, on);
        fill_box(x + lit_w, y, w - lit_w, h, off);
        return;
    }

    int px = 0;
    for (int i = 0; px < w; i++) {
        const int bw = std::min(block_w, w - px);
        fill_box(x + px, y, bw, h, (i < lit) ? on : off);
        px += bw;
        const int gw = std::min(gap_w, w - px);
        fill_box(x + px, y, gw, h, gap);
        px += gw;
    }
}

void Painter::fill_rectangle_except(Rect r, Rect hole, Color c) {
    const int x0 = r.left();
    const int y0 = r.top();
    const int x1 = r.right();
    const int y1 = r.bottom();
    if (x1 <= x0 || y1 <= y0) return;

    const int hx0 = std::max(hole.left(), x0);
    const int hy0 = std::max(hole.top(), y0);
    const int hx1 = std::min(hole.right(), x1);
    const int hy1 = std::min(hole.bottom(), y1);
    if (hx1 <= hx0 || hy1 <= hy0) {
        fill_box(x0, y0, x1 - x0, y1 - y0, c);
        return;
    }

    fill_box(x0, y0, x1 - x0, hy0 - y0, c);
    fill_box(x0, hy0, hx0 - x0, hy1 - hy0, c);
    fill_box(hx1, hy0, x1 - hx1, hy1 - hy0, c);
    fill_box(x0, hy1, x1 - x0, y1 - hy1, c);
}

void Painter::fill_rectangle(Rect r, Color c) {
    display.fill_rectangle(r, c);
}

void Painter::fill_rectangle_unrolled8(Rect r, Color c) {
    display.fill_rectangle_unrolled8(r, c);
}

void Painter::paint_widget_tree(Widget* w) {
    if (ui::is_dirty()) {
        paint_widget(w);
        ui::dirty_clear();
    }
}

void Painter::paint_widget(Widget* w) {
    if (w->hidden()) {
        // Mark widget (and all children) as not drawn.
        w->drawn(false);
    } else {
        // Mark this widget as drawn and recurse.
        w->drawn(true);

        if (w->dirty()) {
            w->paint(*this);
            // Force-paint all children.
            for (const auto child : w->children()) {
                child->set_dirty();
                paint_widget(child);
            }
            w->set_clean();
        } else {
            // Selectively paint all children.
            for (const auto child : w->children()) {
                paint_widget(child);
            }
        }
    }
}

} /* namespace ui */
