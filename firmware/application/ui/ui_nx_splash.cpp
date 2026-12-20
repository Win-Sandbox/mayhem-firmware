/*
 * Copyright (C) 2026 Nextorix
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

#include "ui_nx_splash.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>

#include "ui_nx_mark.hpp"
#include "sd_card.hpp"
#include "theme.hpp"
#include "ui_panels.hpp"
#include "ui_font_fixed_5x8.hpp"
#include "ui_font_fixed_8x16.hpp"

namespace ui {
namespace nx_splash {

namespace {

constexpr int log_lines = 5;
constexpr int label_len = 16;

// Fixed-width labels, one per boot step; step i shows once percent >= 20 * (i + 1),
// matching the 20/40/60/80/100 calls in portapack::init().
constexpr char check_labels[] =
    "NX-CORE // PMEM "
    "PORTAPACK // I2C"
    "SD CARD // MOUNT"
    "LOGIC // CPLD   "
    "AUDIO // DMA    ";
static_assert(sizeof(check_labels) == log_lines * label_len + 1, "labels must be fixed width");

constexpr char version_text[] = VERSION_STRING;
constexpr int version_len = static_cast<int>(sizeof(version_text)) - 1;

// 48-sample damped RF burst waveform (-100..100), pure integer math.
constexpr int8_t scope_wave[48] = {
    0, 2, 5, 3, -4, -9, -6, 7,
    18, 14, -9, -28, -24, 11, 42, 40,
    -10, -58, -56, 14, 78, 74, -22, -96,
    -88, 30, 100, 86, -34, -92, -72, 32,
    74, 54, -26, -54, -36, 18, 34, 20,
    -10, -18, -9, 5, 8, 3, -2, 0};

struct Layout {
    Rect frame;
    int header_y;
    int header_rule;
    int inner_x;
    int inner_w;
    int footer_y;
    int prog_y;
    Rect prog_bar;
    Rect log_box;
    int log_pitch;
    int log_text_y;
    Rect scope_box;
    int hero_top;
    int hero_bottom;
};

Layout make_layout(Rect area) {
    const int x = area.left();
    const int y = area.top();
    const int w = area.width();
    const int h = area.height();
    const bool wide = w >= 300;
    const bool tall = h >= 400;
    const int mx = wide ? 12 : 6;
    const int my = tall ? 10 : 6;

    Layout L{};
    L.frame = {x + mx, y + my, w - 2 * mx, h - 2 * my};
    L.inner_x = L.frame.left() + (wide ? 12 : 8);
    L.inner_w = L.frame.width() - (wide ? 24 : 16);
    L.header_y = L.frame.top() + 5;
    L.header_rule = L.frame.top() + 17;

    L.footer_y = L.frame.bottom() - 12;
    const int prog_h = 12;
    L.prog_y = L.footer_y - prog_h - (tall ? 8 : 5);
    L.prog_bar = {L.inner_x + 26, L.prog_y + 1, L.inner_w - 52, 10};

    L.log_pitch = tall ? 16 : 12;
    const int log_pad = tall ? 8 : 5;
    const int log_h = log_lines * L.log_pitch - (L.log_pitch - 8) + 2 * log_pad;
    const int gap = tall ? 10 : 6;
    L.log_box = {L.inner_x, L.prog_y - gap - log_h, L.inner_w, log_h};
    L.log_text_y = L.log_box.top() + log_pad;

    const int scope_h = tall ? 44 : 30;
    L.scope_box = {L.inner_x, L.log_box.top() - gap - scope_h, L.inner_w, scope_h};

    L.hero_top = L.header_rule + 1;
    L.hero_bottom = L.scope_box.top() - 1;
    return L;
}

void text5(Painter& p, int x, int y, Color fg, Color bg, std::string_view s) {
    p.draw_string({x, y}, font::fixed_5x8, fg, bg, s);
}

void text8(Painter& p, int x, int y, Color fg, Color bg, std::string_view s) {
    p.draw_string({x, y}, font::fixed_8x16, fg, bg, s);
}

// Filled rounded panel with 1 px rounded border, zero corner bleed.
void draw_rounded_panel(Painter& p, Rect r, Color fill, Color border) {
    if (r.width() < 5 || r.height() < 5) return;
    p.fill_rectangle({r.left() + 1, r.top() + 1, r.width() - 2, r.height() - 2}, fill);
    draw_rounded_frame(p, r, border);
}

// Rasterize the master paths at the LCD resolution. The title bar uses
// the same geometry sampled at 13 px, with no second full-size image in ROM.
void draw_hero_mark(Painter& p, int cx, int cy, int height, Color ink) {
    const int x = cx - nx_mark::width(height) / 2;
    const int y = cy - height / 2;
    nx_mark::rasterize(height, [&](int row, int first, int end) {
        p.draw_hline({x + first, y + row}, end - first, ink);
    });
}

int scope_sample_y(int px, int sw, int mid_y, int amp, int y_min, int y_max) {
    constexpr int last = static_cast<int>(sizeof(scope_wave)) - 1;
    const int span = sw - 1;
    const int pos = px * last;
    int idx = pos / span;
    if (idx >= last) idx = last - 1;
    const int rem = pos - idx * span;
    const int v0 = scope_wave[idx];
    const int v1 = scope_wave[idx + 1];
    const int val = v0 + ((v1 - v0) * rem) / span;
    int py = mid_y - (val * amp) / 100;
    if (py < y_min) py = y_min;
    if (py > y_max) py = y_max;
    return py;
}

void draw_scope_trace(Painter& p, Rect scope_box, int prev_v, int v, const ThemeChrome& c) {
    const int sx = scope_box.left() + 3;
    const int sy = scope_box.top() + 3;
    const int sw = scope_box.width() - 6;
    const int sh = scope_box.height() - 6;
    if (sw < 8 || sh < 6 || v <= prev_v) return;

    int x0 = (sw * prev_v) / 100;
    int x1 = (sw * v) / 100;
    if (x0 < 0) x0 = 0;
    if (x1 > sw) x1 = sw;
    if (x1 <= x0) return;

    const int mid_y = sy + (sh >> 1);
    const int amp = (sh - 2) >> 1;
    const int y_min = sy;
    const int y_max = sy + sh - 1;

    int prev_py = x0 > 0 ? scope_sample_y(x0 - 1, sw, mid_y, amp, y_min, y_max)
                         : scope_sample_y(0, sw, mid_y, amp, y_min, y_max);

    for (int px = x0; px < x1; px++) {
        const int py = scope_sample_y(px, sw, mid_y, amp, y_min, y_max);
        const int y_lo = prev_py < py ? prev_py : py;
        const int y_hi = prev_py > py ? prev_py : py;
        p.fill_rectangle({sx + px, y_lo, 1, y_hi - y_lo + 1}, c.accent);
        const int dev = py < mid_y ? (mid_y - py) : (py - mid_y);
        if (dev >= (amp * 3) / 4) {
            p.fill_rectangle({sx + px, py, 1, 1}, c.accent_bright);
        }
        prev_py = py;
    }
}

void format_percent(int v, char (&out)[4]) {
    out[0] = v == 100 ? '1' : ' ';
    out[1] = v >= 10 ? static_cast<char>('0' + (v / 10) % 10) : ' ';
    out[2] = static_cast<char>('0' + v % 10);
    out[3] = '%';
}

}  // namespace

void draw_background(Painter& painter) {
    draw_background(painter, {0, 0, screen_width, screen_height});
}

void draw_background(Painter& painter, Rect area) {
    const auto& c = Theme::chrome();
    painter.fill_rectangle(area, c.canvas);
    if (area.width() < 192 || area.height() < 192) return;

    const Layout L = make_layout(area);
    draw_rounded_frame(painter, L.frame, c.border);

    // The same eight-character version suffix is shown on the home screen.
    text5(painter, L.inner_x, L.header_y, c.accent_bright, c.canvas, ">_ SYSTEM BOOT");

    constexpr int n = version_len < 8 ? version_len : 8;
    const int ver_x = L.inner_x + L.inner_w - n * 5;
    if (ver_x > L.inner_x + 70) {
        text5(painter, ver_x, L.header_y, c.text_dim, c.canvas, {version_text + version_len - n, n});
    }
    painter.draw_hline({L.frame.left() + 1, L.header_rule}, L.frame.width() - 2, c.border_muted);

    // The wordmark and the official symbol share a center line.
    const int hero_h = L.hero_bottom - L.hero_top + 1;
    if (hero_h >= 40) {
        const int cx = area.left() + (area.width() >> 1);
        const bool wide = area.width() >= 300;
        const int gap_word = wide ? 12 : 8;
        const int gap_sub = wide ? 6 : 4;
        const int text_block_h = gap_word + 16 + gap_sub + 8;

        const int available = hero_h - text_block_h - 12;
        // These sizes round both arrowhead arms to equal length and weight.
        const int mark_s = std::min(available, wide ? 104 : 76);
        if (mark_s >= 12 && nx_mark::width(mark_s) + 16 <= L.inner_w) {
            const int mark_w = nx_mark::width(mark_s);
            const int stack_h = mark_s + text_block_h;
            const int top_y = L.hero_top + ((hero_h - stack_h) >> 1);
            const int mark_cy = top_y + (mark_s >> 1);

            // Subtle corner registration ticks around the hero mark.
            const int pad = wide ? 8 : 6;
            const int bx0 = cx - mark_w / 2 - pad;
            const int by0 = mark_cy - (mark_s >> 1) - pad;
            const int bx1 = bx0 + mark_w + 2 * pad - 1;
            const int by1 = mark_cy + (mark_s >> 1) + pad - 1;
            if (bx0 >= L.inner_x && bx1 < L.inner_x + L.inner_w && by0 >= L.hero_top && by1 <= L.hero_bottom) {
                constexpr int tk = 4;
                painter.draw_hline({bx0, by0}, tk, c.border_muted);
                painter.draw_vline({bx0, by0}, tk, c.border_muted);
                painter.draw_hline({bx1 - tk + 1, by0}, tk, c.border_muted);
                painter.draw_vline({bx1, by0}, tk, c.border_muted);
                painter.draw_hline({bx0, by1}, tk, c.border_muted);
                painter.draw_vline({bx0, by1 - tk + 1}, tk, c.border_muted);
                painter.draw_hline({bx1 - tk + 1, by1}, tk, c.border_muted);
                painter.draw_vline({bx1, by1 - tk + 1}, tk, c.border_muted);
            }

            draw_hero_mark(painter, cx, mark_cy, mark_s, c.accent);

            // NEXTORIX wordmark (fixed_8x16).
            const int wy = top_y + mark_s + gap_word;
            if (wy + 16 <= L.hero_bottom + 1) {
                const std::string_view word = L.inner_w >= 120 ? std::string_view{"N E X T O R I X"}
                                                               : std::string_view{"NEXTORIX"};
                const int wx = cx - ((static_cast<int>(word.size()) * 8) >> 1);
                text8(painter, wx, wy, c.text, c.canvas, word);
            }

            // Leave a gap between the product name and both rules.
            const int sub_y = wy + 16 + gap_sub;
            if (sub_y + 8 <= L.hero_bottom + 1) {
                constexpr std::string_view profile{"PORTAPACK // MAYHEM"};
                const int pw = static_cast<int>(profile.size()) * 5;
                const int px = cx - (pw >> 1);
                text5(painter, px, sub_y, c.text_dim, c.canvas, profile);
                const int rule_w = wide ? 24 : 14;
                if (px - rule_w - 6 >= L.inner_x) {
                    painter.draw_hline({px - rule_w - 6, sub_y + 3}, rule_w, c.border_muted);
                    painter.draw_hline({px + pw + 6, sub_y + 3}, rule_w, c.border_muted);
                }
            }
        }
    }

    // Oscilloscope window: thin rounded frame + faint graticule.
    draw_rounded_frame(painter, L.scope_box, c.border_muted);
    const int sx = L.scope_box.left() + 3;
    const int sw = L.scope_box.width() - 6;
    const int mid_y = L.scope_box.top() + (L.scope_box.height() >> 1);
    for (int px = 0; px < sw; px += 4) {
        painter.fill_rectangle({sx + px, mid_y, 1, 1}, c.border_muted);
    }
    for (int q = 1; q <= 3; q++) {
        const int tx = sx + (sw * q) / 4;
        painter.draw_vline({tx, L.scope_box.top() + 1}, 2, c.border_muted);
        painter.draw_vline({tx, L.scope_box.bottom() - 3}, 2, c.border_muted);
    }

    // Boot log panel: subtle graphite surface card.
    draw_rounded_panel(painter, L.log_box, c.surface, c.border_muted);

    // Progress bar row: label, rounded track and initial 0%.
    text5(painter, L.inner_x, L.prog_y + 2, c.accent, c.canvas, "BOOT");
    draw_rounded_frame(painter, L.prog_bar, c.border_muted);
    text5(painter, L.inner_x + L.inner_w - 20, L.prog_y + 2, c.text_dim, c.canvas, "  0%");
}

static void paint_progress(Painter& painter, uint8_t percent, Rect area, bool incremental) {
    if (area.width() < 192 || area.height() < 192) return;
    const auto& c = Theme::chrome();
    const Layout L = make_layout(area);
    const int v = percent > 100 ? 100 : static_cast<int>(percent);

    // Incremental boot log steps (20/40/60/80/100).
    const int lx = L.log_box.left() + 8;
    const int badge_x = L.log_box.right() - 8 - 6 * 5;
    int ly = L.log_text_y;
    for (int i = 0; i < log_lines && v >= 20 * (i + 1); i++, ly += L.log_pitch) {
        if (incremental && v >= 20 * (i + 2)) continue;
        const bool missing_sd = (i == 2) && (sd_card::status() != sd_card::Status::Mounted);
        char idx[2] = {'0', static_cast<char>('1' + i)};
        text5(painter, lx, ly, c.text_off, c.surface, {idx, 2});
        text5(painter, lx + 15, ly, c.text, c.surface, {check_labels + i * label_len, label_len});
        text5(painter, badge_x, ly, missing_sd ? c.alert : c.ok, c.surface,
              missing_sd ? "[ -- ]" : "[ OK ]");
    }

    // The decorative trace advances with the actual boot stages.
    const int prev_v = incremental ? (v >= 20 ? v - 20 : 0) : 0;
    draw_scope_trace(painter, L.scope_box, prev_v, v, c);

    // Segmented amber progress bar inside the rounded track.
    const Rect bar_inner{
        L.prog_bar.left() + 2,
        L.prog_bar.top() + 2,
        L.prog_bar.width() - 4,
        L.prog_bar.height() - 4};
    if (bar_inner.width() > 4 && bar_inner.height() > 0) {
        painter.draw_segmented_bar(bar_inner, static_cast<uint32_t>(v), 100, c.accent, c.elevated, c.canvas, 6, 2);
    }

    char pct[4];
    format_percent(v, pct);
    text5(painter, L.inner_x + L.inner_w - 20, L.prog_y + 2,
          v >= 100 ? c.accent_bright : c.text, c.canvas, {pct, 4});

    // The title changes only when the screen can actually accept input.
    if (!incremental && v >= 100) {
        text5(painter, L.inner_x, L.header_y, c.accent_bright, c.canvas, ">_ SYSTEM READY");
        constexpr std::string_view prompt{"TAP OR PRESS SELECT"};
        const int pw = static_cast<int>(prompt.size()) * 5;
        const int px = area.left() + ((area.width() - pw) >> 1);
        if (px >= L.inner_x && px + pw <= L.inner_x + L.inner_w) {
            text5(painter, px, L.footer_y, c.accent_bright, c.canvas, prompt);
        }
    }
}

void draw_progress(Painter& painter, uint8_t percent) {
    paint_progress(painter, percent, {0, 0, screen_width, screen_height}, true);
}

void draw_progress(Painter& painter, uint8_t percent, Rect area) {
    paint_progress(painter, percent, area, false);
}

} /* namespace nx_splash */
} /* namespace ui */
