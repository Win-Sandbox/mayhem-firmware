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

#include <cstddef>
#include <string_view>

#include "sd_card.hpp"
#include "theme.hpp"
#include "ui_font_fixed_8x16.hpp"

namespace ui {
namespace nx_splash {

namespace {

// Everything sits on the 8x16 character grid. The frame is a dashed rule through the
// middle of the first/last character cells of the area, with "+" corners; the title,
// version and footer are embedded in it. The boot log is anchored to the area bottom
// so draw_progress() needs no layout state from draw_background().
constexpr int log_lines = 5;
constexpr int label_len = 16;
constexpr int bar_cells = 16;
constexpr int block_w = 26 * 8;                         // "BOOT " + bar + " 100%"
constexpr int progress_y = 40;                          // progress row top, above area bottom
constexpr int log_y = progress_y + 8 + log_lines * 16;  // first log line, above area bottom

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
constexpr int version_len = sizeof(version_text) - 1;

void box(Painter& p, int x, int y, int w, int h, Color c) {
    if (w > 0) p.fill_rectangle({x, y, w, h}, c);
}

void text(Painter& p, int x, int y, Color fg, std::string_view s) {
    p.draw_string({x, y}, font::fixed_8x16, fg, Theme::chrome().canvas, s);
}

// "----" along the 8 px column grid (6 on / 2 off), "|" along the 16 px row grid (12 on / 4 off).
void dashes(Painter& p, int x, int y, int len, bool vertical, Color c) {
    const int step = vertical ? 16 : 8;
    const int on = step - (step >> 2);
    for (int i = 0; i < len; i += step) {
        const int n = len - i < on ? len - i : on;
        if (vertical)
            box(p, x, y + i, 1, n, c);
        else
            box(p, x + i, y, n, 1, c);
    }
}

// Nextorix wing mark in an s x s box (preview_welcome / boot_gate2): a lower-left wedge,
// a band rising from its hypotenuse into a top-right block, and a thin arm hanging from
// that block down the right edge. At most three runs per row, no overdraw.
void draw_logo(Painter& p, int x, int y, int s, Color c) {
    const int band = (s >> 3) + (s >> 4);  // ~2/11 of s: band width, block height
    const int arm = s >> 2;                // block width, arm length
    const int thin = s >> 4;               // arm thickness
    for (int row = 0; row < s; row++, y++) {
        int wedge = row + 1;      // [0, wedge)
        int bs = s - row - band;  // band [bs, be)
        int be = s - row;
        // block (top rows) / arm (below it): [ks, s)
        const int ks = row < band ? s - arm : (row < arm ? s - thin : s);
        if (be >= ks) {  // band runs into the block
            if (ks < bs) bs = ks;
            be = s;
        } else {
            box(p, x + ks, y, s - ks, 1, c);
        }
        if (bs <= wedge) {  // band runs into the wedge
            if (be > wedge) wedge = be;
        } else {
            box(p, x + bs, y, be - bs, 1, c);
        }
        box(p, x, y, wedge, 1, c);
    }
}

}  // namespace

void draw_background(Painter& painter) {
    draw_background(painter, {0, 0, screen_width, screen_height});
}

void draw_background(Painter& painter, Rect area) {
    const auto& c = Theme::chrome();
    const int x = area.left();
    const int y = area.top();
    const int w = area.width();
    const int h = area.height();
    // Frame lines run through the middle of the first/last character cell and text row.
    const int l = x + 3;
    const int r = x + w - 4;
    const int t = y + 8;
    const int b = y + h - 8;
    const int cells = (r - l) >> 3;  // whole cells along the top/bottom rule

    painter.fill_rectangle(area, c.canvas);
    for (int k = 0; k < 2; k++) {
        dashes(painter, l, k ? b : t, r - l + 1, false, c.border);
        dashes(painter, k ? r : l, t, b - t + 1, true, c.border);
    }
    for (int k = 0; k < 4; k++) {  // "+" corners
        const int cx = (k & 1) ? r : l;
        const int cy = (k & 2) ? b : t;
        box(painter, cx - 2, cy, 5, 1, c.accent);
        box(painter, cx, cy - 2, 1, 5, c.accent);
    }

    // The last eight characters identify the build even on the 240 px LCD.
    constexpr int n = version_len < 8 ? version_len : 8;
    if (cells >= 24) {
        text(painter, l + 8, y, c.accent, " NX // AMBER ");
        text(painter, l + ((cells - 1 - n) << 3), y, c.text_dim, {version_text + version_len - n, n});
#ifdef H4_SD_RX
        constexpr std::string_view profile{" RX // SD CARD "};
#else
        constexpr std::string_view profile{" RX // ONBOARD "};
#endif
        text(painter, l + ((cells - static_cast<int>(profile.size())) / 2) * 8, y + h - 16, c.text_dim, profile);
    }

    // Wing mark and wordmark, centred between the title row and the boot log.
    const int top = y + 16;
    const int avail = y + h - log_y - top;
    int s = w >> 1;
    if (s > avail - 40) s = avail - 40;
    if (s > 0) {
        const int ly = top + ((avail - s - 24) >> 1);
        const int wx = x + ((w - 16 * 8) >> 1);
        draw_logo(painter, x + ((w - s) >> 1), ly, s, c.accent);
        text(painter, wx, ly + s + 8, c.accent, "NEXTORIX");
        text(painter, wx + 8 * 8, ly + s + 8, c.text, " // CORE");
    }
}

static void paint_progress(Painter& painter, uint8_t percent, Rect area, bool incremental) {
    const auto& c = Theme::chrome();
    const int x = area.left() + ((area.width() - block_w) >> 1);
    const int py = area.bottom() - progress_y;
    int v = percent > 100 ? 100 : percent;

    // During boot each step arrives once. A standalone splash needs the entire log.
    int ly = area.bottom() - log_y;
    for (int i = 0; i < log_lines && v >= 20 * (i + 1); i++, ly += 16) {
        if (incremental && v >= 20 * (i + 2)) continue;
        const bool missing_sd = i == 2 && sd_card::status() != sd_card::Status::Mounted;
        text(painter, x, ly, missing_sd ? c.alert : c.ok, missing_sd ? "[ -- ]" : "[ OK ]");
        text(painter, x + 7 * 8, ly, c.text, {check_labels + i * label_len, label_len});
    }

    // "BOOT ######---------- 40%": 16 segments, one per character cell.
    if (!incremental || v <= 20) text(painter, x, py, c.accent, "BOOT");
    painter.draw_segmented_bar({x + 5 * 8, py + 4, bar_cells * 8, 8}, v, 100, c.accent, c.text_off, c.canvas, 6, 2);

    char pct[] = "  0%";  // right-aligned, no division
    if (v == 100) {
        pct[0] = '1';
        pct[1] = '0';
        v = 0;
    } else if (v >= 10) {
        pct[1] = '0';
        for (; v >= 10; v -= 10) pct[1]++;
    }
    pct[2] += v;
    text(painter, x + 22 * 8, py, c.text, {pct, 4});
}

void draw_progress(Painter& painter, uint8_t percent) {
    paint_progress(painter, percent, {0, 0, screen_width, screen_height}, true);
}

void draw_progress(Painter& painter, uint8_t percent, Rect area) {
    paint_progress(painter, percent, area, false);
}

} /* namespace nx_splash */
} /* namespace ui */
