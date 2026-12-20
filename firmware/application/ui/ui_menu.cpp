/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#include "ui_menu.hpp"
#include "rtc_time.hpp"
#include "utility.hpp"
#include <string_view>

namespace ui {

/* MenuItemView **********************************************************/

void MenuItemView::set_item(MenuItem* item_) {
    item = item_;
    scroll_offset = 0;
    can_scroll = false;
}

void MenuItemView::highlight() {
    set_highlighted(true);
    scroll_offset = 0;
    set_dirty();
}

void MenuItemView::unhighlight() {
    set_highlighted(false);
    scroll_offset = 0;
    set_dirty();
}

void MenuItemView::set_scroll_offset(size_t offset) {
    if (can_scroll && scroll_offset != offset) {
        scroll_offset = offset;
        set_dirty();
    }
}

void MenuItemView::paint(Painter& painter) {
    const auto rect = screen_rect();
    const auto& chrome = Theme::chrome();

    const Font& text_font = style().font;
    const int char_width = text_font.char_width();
    const int line_height = text_font.line_height();

    if (!item || char_width <= 0 || line_height <= 0 || rect.width() < 3 || rect.height() < line_height + 2) {
        painter.fill_rectangle(rect, chrome.canvas);
        return;
    }

    const int margin_x = char_width / 2;
    const bool active = highlighted() && (parent()->has_focus() || keep_highlight);

    // Use the same inverse selection as the app grid. Embedded colour
    // escapes require a dark background to keep their own colours readable.
    const bool inverse = active && item->text.find('\x1B') == std::string::npos;
    const Color bg_color = inverse ? chrome.accent : active ? chrome.elevated
                                                            : chrome.surface;
    const Color text_color = inverse ? Color::black() : active ? chrome.accent_bright
                                                               : chrome.text;
    const Color size_color = inverse ? Color::black() : chrome.text_dim;
    Color icon_color = active ? text_color : item->color;
    if (icon_color.v == bg_color.v) icon_color = text_color;

    const int offset_x = item->bitmap ? 26 : 6;
    const int text_x = rect.left() + offset_x;
    const int text_y = rect.top() + (rect.height() - line_height) / 2;

    std::string_view full_text = item->text;
    std::string_view file_name = full_text;
    std::string_view file_size_text = "";

    auto tab_pos = full_text.find('\t');
    if (tab_pos != std::string_view::npos) {
        file_size_text = full_text.substr(tab_pos + 1);
        file_name = full_text.substr(0, tab_pos);
    }

    // Keep one full cell between a long name and the right-aligned size.
    // In narrow panes give the name priority over a clipped size.
    const int available = rect.width() - offset_x - margin_x;
    size_t columns = available > 0 ? available / char_width : 0;
    if (!file_size_text.empty() && columns > file_size_text.size() + 1)
        columns -= file_size_text.size() + 1;
    else
        file_size_text = {};

    can_scroll = columns && file_name.size() > columns;
    if (can_scroll && scroll_offset > file_name.size() - columns)
        scroll_offset %= file_name.size() - columns + 1;
    const auto display_name = file_name.substr(active && can_scroll ? scroll_offset : 0, columns);
    const bool draw_text = columns != 0;

    // Escape sequences take no width, so only a plain name can be left out of the fill.
    Rect name_rect{};
    if (draw_text && display_name.find('\x1B') == std::string_view::npos) {
        name_rect = {text_x, text_y, static_cast<int>(display_name.length()) * char_width, line_height};
    }

    // Keep a one-pixel rule between adjacent rows. A small gutter marker
    // distinguishes focus even when the label contains colour escapes.
    Rect body{rect.left(), rect.top(), rect.width(), rect.height() - 1};
    painter.draw_hline({rect.left(), rect.bottom() - 1}, rect.width(), chrome.border_muted);
    if (active && !inverse) {
        painter.fill_rectangle({rect.left(), rect.top(), 2, body.height()}, chrome.accent);
        body = {rect.left() + 2, rect.top(), rect.width() - 2, body.height()};
    }

    painter.fill_rectangle_except(body, name_rect, bg_color);

    if (item->bitmap && rect.width() >= 4 + item->bitmap->size.width() &&
        rect.height() >= 4 + item->bitmap->size.height()) {
        painter.draw_bitmap(
            {rect.left() + 4, rect.top() + (rect.height() - item->bitmap->size.height()) / 2},
            *item->bitmap,
            icon_color,
            bg_color);
    }

    if (!draw_text) return;

    const Style text_style{.font = text_font, .background = bg_color, .foreground = text_color};
    painter.draw_string({text_x, text_y}, text_style, display_name);

    if (!file_size_text.empty()) {
        int file_size_width = static_cast<int>(file_size_text.length()) * char_width;
        int file_size_x = rect.width() - file_size_width - margin_x;

        if (file_size_x > offset_x) {
            const Style size_style{.font = text_font, .background = bg_color, .foreground = size_color};
            painter.draw_string({rect.left() + file_size_x, text_y}, size_style, file_size_text);
        }
    }
}

/* MenuView **************************************************************/

MenuView::MenuView(
    Rect new_parent_rect,
    bool keep_highlight)
    : keep_highlight{keep_highlight} {
    set_parent_rect(new_parent_rect);

    set_focusable(true);

    signal_token_tick_second = rtc_time::signal_tick_second += [this]() {
        this->on_tick_second();
    };

    add_child(&arrow_more);
    arrow_more.set_focusable(false);
}

MenuView::~MenuView() {
    rtc_time::signal_tick_second -= signal_token_tick_second;
}

void MenuView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);

    const int height = size().height();
    displayed_max = height > 0 ? height / item_height : 0;
    const int footer = height - static_cast<int>(displayed_max * item_height);
    arrow_more.hidden(footer < 8 || size().width() < 12);
    if (!arrow_more.hidden())
        arrow_more.set_parent_rect({size().width() - 12, height - (footer + 8) / 2, 8, 8});

    // Keep existing row widgets across resizes. This also keeps hit testing
    // independent of where the footer sits in the child list.
    while (menu_item_views.size() > displayed_max) {
        remove_child(menu_item_views.back().get());
        menu_item_views.pop_back();
    }
    while (menu_item_views.size() < displayed_max) {
        auto item = std::make_unique<MenuItemView>(keep_highlight);
        add_child(item.get());
        menu_item_views.push_back(std::move(item));
    }
    for (size_t i = 0; i < displayed_max; ++i)
        menu_item_views[i]->set_parent_rect({0, static_cast<Coord>(i * item_height), size().width(), static_cast<Coord>(item_height)});

    if (displayed_max && highlighted_item >= offset + displayed_max)
        offset = highlighted_item - displayed_max + 1;
    if (offset + displayed_max > menu_items.size())
        offset = menu_items.size() > displayed_max ? menu_items.size() - displayed_max : 0;

    update_items();
}

void MenuView::increment_scroll() {
    if (menu_items.empty()) return;
    const size_t view_index = highlighted_item - offset;
    if (view_index >= menu_item_views.size()) {
        return;
    }
    // The MenuView checks if the currently highlighted item needs scrolling
    scroll_offset++;
    auto* view = item_view(view_index);
    if (view) {
        view->set_scroll_offset(scroll_offset);
    }
}

void MenuView::paint(Painter& painter) {
    // Item views are full width and fill their own rows; only the area below them is left.
    const auto r = screen_rect();
    const int rows_height = static_cast<int>(menu_item_views.size() * item_height);

    if (rows_height < r.height()) {
        painter.fill_rectangle_except(
            {r.left(), r.top() + rows_height, r.width(), r.height() - rows_height},
            arrow_more.hidden() ? Rect{} : arrow_more.screen_rect(),
            Theme::chrome().canvas);
    }
}

void MenuView::on_tick_second() {
    if (!has_focus() && !keep_highlight) return;
    increment_scroll();
}

void MenuView::clear() {
    for (auto& item : menu_item_views)
        item->set_item(nullptr);

    menu_items.clear();
    highlighted_item = 0;
    offset = 0;
    reset_scroll();
    update_items();
}

size_t MenuView::item_count() const {
    return menu_items.size();
}

void MenuView::add_item(MenuItem&& new_item) {
    menu_items.push_back(std::move(new_item));

    update_items();
}

void MenuView::add_items(std::initializer_list<MenuItem> new_items) {
    menu_items.insert(menu_items.end(), new_items);
    update_items();
}

void MenuView::update_items() {
    size_t i = 0;

    // A steady indicator stays readable without invalidating the LCD each second.
    more = menu_items.size() > displayed_max + offset;
    arrow_more.set_background(Theme::chrome().canvas);
    arrow_more.set_foreground(more ? Theme::chrome().accent : Theme::chrome().canvas);

    for (auto& item : menu_item_views) {
        if (i + offset >= menu_items.size()) {
            item->set_item(nullptr);
            item->unhighlight();
            ++i;
            continue;
        }

        // Assign item data to MenuItemViews according to offset
        item->set_item(&menu_items[i + offset]);
        item->set_dirty();

        if (highlighted_item == (i + offset)) {
            item->highlight();
        } else
            item->unhighlight();

        i++;
    }
}

MenuItemView* MenuView::item_view(size_t index) const {
    return menu_item_views[index].get();
}

bool MenuView::set_highlighted(int32_t new_value) {
    int32_t item_count = (int32_t)menu_items.size();

    if (new_value < 0 || item_count == 0 || !displayed_max)
        return false;

    if (new_value >= item_count)
        new_value = item_count - 1;

    if (((uint32_t)new_value > offset) && ((new_value - offset) >= displayed_max)) {
        // Shift MenuView up
        highlighted_item = new_value;
        offset = new_value - displayed_max + 1;
        update_items();
    } else if ((uint32_t)new_value < offset) {
        // Shift MenuView down
        highlighted_item = new_value;
        offset = new_value;
        update_items();
    } else {
        // Just update highlight
        item_view(highlighted_item - offset)->unhighlight();
        highlighted_item = new_value;
        item_view(highlighted_item - offset)->highlight();
    }

    reset_scroll();

    if (on_highlight)
        on_highlight();

    return true;
}

uint32_t MenuView::highlighted_index() const {
    return highlighted_item;
}

void MenuView::on_focus() {
    if (!displayed_max || menu_items.empty()) return;
    item_view(highlighted_item - offset)->highlight();
}

void MenuView::on_blur() {
    if (!keep_highlight && displayed_max && !menu_items.empty())
        item_view(highlighted_item - offset)->unhighlight();
}

bool MenuView::on_touch(const TouchEvent event) {
    // Release coordinates may already be reset. Only a new row needs a
    // highlight callback (File Manager reads SD metadata in that callback).
    if (event.type == TouchEvent::Type::End) return true;
    for (size_t i = 0; i < menu_item_views.size() && i + offset < menu_items.size(); ++i) {
        if (menu_item_views[i]->screen_rect().contains(event.point)) {
            if (event.type == TouchEvent::Type::Start) focus();
            return highlighted_item == i + offset || set_highlighted(i + offset);
        }
    }
    return false;
}

bool MenuView::on_key(const KeyEvent key) {
    switch (key) {
        case KeyEvent::Up:
            return set_highlighted(highlighted_item - 1);

        case KeyEvent::Down:
            return set_highlighted(highlighted_item + 1);

        case KeyEvent::Right:
            if (on_right) {
                on_right();
            }
            [[fallthrough]];
        case KeyEvent::Select:
            // NB: a MenuView can legitimately be empty (e.g. after clear()) while
            // still holding focus; indexing menu_items unchecked faults there.
            if (highlighted_item < menu_items.size() && menu_items[highlighted_item].on_select) {
                menu_items[highlighted_item].on_select(key);
            }
            return true;

        case KeyEvent::Left:
            if (on_left) {
                on_left();
            }
            return true;

        default:
            return false;
    }
}

bool MenuView::on_keyboard(const KeyboardEvent key) {
    if (key == '-') return set_highlighted(highlighted_item - 1);
    if (key == '+') return set_highlighted(highlighted_item + 1);
    if (key == 10) {
        if (highlighted_item < menu_items.size() && menu_items[highlighted_item].on_select) {
            menu_items[highlighted_item].on_select(KeyEvent::Right);
        }
        return true;
    }

    return false;
}

bool MenuView::on_encoder(const EncoderEvent event) {
    const auto index = static_cast<int64_t>(highlighted_item) + event;
    set_highlighted(clip<int64_t>(index, 0, INT32_MAX));
    return true;
}

/* TODO: This could be handled by default behavior, if the UI stack were to
 * transmit consumable events from the top of the hit-stack down, and each
 * MenuItem could respond to a touch and update its parent MenuView.
 */
/*
bool MenuView::on_touch(const TouchEvent event) {
        size_t i = 0;
        for(const auto child : children_) {
                if( child->screen_rect().contains(event.point) ) {
                        return set_highlighted(i);
                }
                i++;
        }

        return false;
}
*/
} /* namespace ui */
