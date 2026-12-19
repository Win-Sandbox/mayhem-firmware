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

#ifndef __UI_PAINTER_H__
#define __UI_PAINTER_H__

#include "ui.hpp"
#include "ui_text.hpp"

#include <string_view>

namespace ui {

struct Style {
    const Font& font;
    const Color background;
    const Color foreground;

    Style invert() const;
};

/* Sometimes mutation is just the more readable thing... */
struct MutableStyle {
    const Font* font;
    Color background;
    Color foreground;

    MutableStyle(const Style& s)
        : font{&s.font},
          background{s.background},
          foreground{s.foreground} {}

    void invert() {
        std::swap(background, foreground);
    }

    operator Style() const {
        return {
            .font = *font,
            .background = background,
            .foreground = foreground};
    }
};

class Widget;

class Painter {
   public:
    Painter() {};

    Painter(const Painter&) = delete;
    Painter(Painter&&) = delete;

    int draw_char(Point p, const Style& style, char c, uint8_t zoom_factor = 1);

    int draw_string(Point p, const Style& style, std::string_view text);
    int draw_string(Point p, const Font& font, Color foreground, Color background, std::string_view text);

    void draw_bitmap(Point p, const Bitmap& bitmap, Color background, Color foreground);

    void draw_rectangle(Rect r, Color c);
    void fill_rectangle(Rect r, Color c);
    void fill_rectangle_unrolled8(Rect r, Color c);

    void paint_widget_tree(Widget* w);

    void draw_hline(Point p, int width, Color c);
    void draw_vline(Point p, int height, Color c);

    // 1px outline of r. With cut_corners the 4 corner pixels are left untouched.
    void draw_frame(Rect r, Color c, bool cut_corners = false);

    // Outer 1px frame on r, inner 1px frame on r inset by (1 + gap).
    void draw_double_frame(Rect r, Color outer, Color inner, int gap = 1, bool cut_corners = false);

    // Solid vertical bar `thickness` px wide on the left edge of r, inside r.
    void draw_focus_bar(Rect r, Color c, int thickness = 2);

    // Segmented bar filling all of r: blocks of block_w px separated by gap_w px.
    // The first value*n_blocks/max blocks use `on`, the rest `off`, gaps use `gap`. max == 0 -> nothing lit.
    void draw_segmented_bar(Rect r, uint32_t value, uint32_t max, Color on, Color off, Color gap, int block_w = 4, int gap_w = 1);

    // Fill r except `hole` (hole is clamped to r; empty hole -> plain fill). At most 4 runs.
    void fill_rectangle_except(Rect r, Rect hole, Color c);

   private:
    void paint_widget(Widget* w);
};

} /* namespace ui */

#endif /*__UI_PAINTER_H__*/
