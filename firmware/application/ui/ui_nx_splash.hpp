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

#ifndef __UI_NX_SPLASH_H__
#define __UI_NX_SPLASH_H__

#include <cstdint>

#include "ui_painter.hpp"

namespace ui {
namespace nx_splash {

// Full static boot screen: graphite canvas, thin rounded rules, header/version,
// central Nextorix mark (from ui_nx_mark.hpp), wordmark, scope
// frame, boot log panel and progress track.
void draw_background(Painter& painter);
void draw_background(Painter& painter, Rect area);

// Incremental boot log steps (20/40/60/80/100), progress waveform
// and segmented progress bar for percent (0..100).
// The full-screen boot sequence updates incrementally; the explicit-area
// overload paints all completed steps in a single pass and shows the tap/press
// prompt at 100%.
void draw_progress(Painter& painter, uint8_t percent);
void draw_progress(Painter& painter, uint8_t percent, Rect area);

} /* namespace nx_splash */
} /* namespace ui */

#endif /*__UI_NX_SPLASH_H__*/
