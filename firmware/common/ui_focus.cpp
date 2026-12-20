/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#include "ui_focus.hpp"
#include "ui_widget.hpp"

#include <cstdint>

#include <cstdlib>

#define pow2(x) ((x) * (x))

namespace ui {

Widget* FocusManager::focus_widget() const {
    return focus_widget_;
}

void FocusManager::setMirror(Widget* const mirror_widget) {
    mirror_widget_ = mirror_widget;
}

void FocusManager::clearMirror() {
    mirror_widget_ = nullptr;
}

void FocusManager::set_focus_widget(Widget* const new_focus_widget) {
    // Widget already has focus.
    if (new_focus_widget == focus_widget()) {
        return;
    }

    if (new_focus_widget) {
        if (!new_focus_widget->focusable())
            return;
    }

    // Blur old widget.
    // NB: This will crash if the focus_widget is a destroyed instance.
    if (focus_widget()) {
        focus_widget()->on_blur();
        focus_widget()->set_dirty();
    }

    focus_widget_ = new_focus_widget;

    if (focus_widget()) {
        focus_widget()->on_focus();
        focus_widget()->set_dirty();
    }
}

static int32_t rect_distances(
    const KeyEvent direction,
    const Rect& rect_start,
    const Rect& rect_end) {
    Coord on_axis_max, on_axis_min;

    switch (direction) {
        case KeyEvent::Right:
            on_axis_max = rect_end.left();
            on_axis_min = rect_start.right();
            break;

        case KeyEvent::Left:
            on_axis_max = rect_start.left();
            on_axis_min = rect_end.right();
            break;

        case KeyEvent::Down:
            on_axis_max = rect_end.top();
            on_axis_min = rect_start.bottom();
            break;

        case KeyEvent::Up:
            on_axis_max = rect_start.top();
            on_axis_min = rect_end.bottom();
            break;

        default:
            return -1;
    }

    Coord on_axis_distance = on_axis_max - on_axis_min;
    if (on_axis_distance < 0) {
        return -1;
    }

    Coord perpendicular_axis_start, perpendicular_axis_end;

    switch (direction) {
        case KeyEvent::Right:
        case KeyEvent::Left:
            perpendicular_axis_start = rect_start.center().y();
            perpendicular_axis_end = rect_end.center().y();
            break;

        case KeyEvent::Up:
        case KeyEvent::Down:
            perpendicular_axis_start = rect_start.center().x();
            perpendicular_axis_end = rect_end.center().x();
            break;

        default:
            return -1;
    }

    switch (direction) {
        case KeyEvent::Right:
        case KeyEvent::Left:
            return pow2(std::abs(perpendicular_axis_end - perpendicular_axis_start) + 1) * (on_axis_distance + 1);
            break;

        case KeyEvent::Up:
        case KeyEvent::Down:
            return (std::abs(perpendicular_axis_end - perpendicular_axis_start) + 1) * pow2(on_axis_distance + 1);
            break;

        default:
            return 0;
    }
}

namespace {

// Keep only the best candidate and the first Back button in traversal order.
// Strict comparison preserves the old first-in-tree tie break.
struct FocusSearch {
    KeyEvent event;
    Rect from;
    Widget* nearest{};
    Widget* back{};
    int32_t best{-1};

    void visit(Widget* parent, Point origin) {
        for (auto* child : parent->children()) {
            if (child->hidden()) continue;
            const Rect rect = child->parent_rect() + origin;
            if (child->focusable()) {
                if (!back && child->id == -1) back = child;
                if (event != KeyEvent::Back) {
                    const auto distance = rect_distances(event, from, rect);
                    if (distance >= 0 && (best < 0 || distance < best)) {
                        best = distance;
                        nearest = child;
                    }
                }
            }
            if (event == KeyEvent::Back && back) return;
            visit(child, rect.location());
            if (event == KeyEvent::Back && back) return;
        }
    }
};

}  // namespace

void FocusManager::update(Widget* const top_widget, const KeyEvent event) {
    if (mirror_widget_ && mirror_widget_->on_key(event)) return;
    if (!focus_widget()) return;

    FocusSearch search{event, focus_widget()->screen_rect()};
    search.visit(top_widget, top_widget->screen_pos());
    if (search.nearest) {
        set_focus_widget(search.nearest);
    } else if (search.back && (event == KeyEvent::Back || (event == KeyEvent::Left && focus_widget()->id >= 0))) {
        set_focus_widget(search.back);
    }
}

} /* namespace ui */
