/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2019 Elia Yehuda (z4ziggy)
 * Copyright (C) 2023 Mark Thompson
 * Copyright (C) 2024 u-foka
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

#include "ui_btngrid.hpp"
#include "rtc_time.hpp"
#include "sd_card.hpp"
#include <algorithm>

namespace ui {

/* BtnGridView **************************************************************/

BtnGridView::BtnGridView(
    Rect new_parent_rect,
    bool keep_highlight)
    : keep_highlight{keep_highlight} {
    if (screen_height == 480) {
        button_h = 64;
    }
    set_parent_rect(new_parent_rect);
    set_focusable(true);
    button_pgup.set_focusable(false);
    button_pgup.on_select = [this](Button&) {
        page_up();
    };

    button_pgdown.set_focusable(false);
    button_pgdown.on_select = [this](Button&) {
        page_down();
    };

    button_pgup.set_style(Theme::getInstance()->bg_darkest_small);
    button_pgdown.set_style(Theme::getInstance()->bg_darkest_small);

    add_child(&button_pgup);
    add_child(&button_pgdown);
}

BtnGridView::~BtnGridView() {
}

void BtnGridView::set_max_rows(int rows) {
    rows_ = std::max(1, rows);
}

int BtnGridView::rows() {
    return rows_;
}

void BtnGridView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);

    const int height = new_parent_rect.height();
    const int width = new_parent_rect.width();
    const int footer_height = show_arrows ? 16 : 0;
    const int space_available = std::max(0, height - footer_height);
    button_w = width / rows_;
    displayed_max = button_w > 0 && button_h > 0 ? (space_available / button_h) * rows_ : 0;

    button_pgup.set_parent_rect({0, space_available, width / 2, footer_height});
    button_pgdown.set_parent_rect({width / 2, space_available, width - width / 2, footer_height});

    // Retain existing widgets when the geometry changes.
    while (menu_item_views.size() > displayed_max) {
        auto* item = menu_item_views.back().get();
        if (parent() && item->has_focus()) item->blur();
        remove_child(item);
        menu_item_views.pop_back();
    }
    while (menu_item_views.size() < displayed_max) {
        auto item = std::make_unique<NewButton>();
        add_child(item.get());
        item->set_vertical_center(true);
        menu_item_views.push_back(std::move(item));
    }
    for (size_t c = 0; c < displayed_max; ++c) {
        menu_item_views[c]->set_parent_rect({(int)(c % rows_) * button_w,
                                             (int)(c / rows_) * button_h,
                                             button_w, button_h});
    }

    // A hidden menu retains its last selection until it is repopulated.
    if (!menu_items.empty() && displayed_max) {
        offset -= offset % rows_;
        set_highlighted(highlighted_item, true);
    } else {
        update_items();
        show_hide_arrows();
    }
}

void BtnGridView::set_arrow_up_enabled(bool enabled) {
    enabled = show_arrows && enabled;
    if (arrow_up_enabled != enabled) set_dirty();
    arrow_up_enabled = enabled;
    button_pgup.hidden(!enabled);
    if (enabled) {
        const char* label = offset ? "< PREV" : "< FIRST";
        if (button_pgup.text() != label) button_pgup.set_text(label);
    }
}

void BtnGridView::set_arrow_down_enabled(bool enabled) {
    enabled = show_arrows && enabled;
    if (arrow_down_enabled != enabled) set_dirty();
    arrow_down_enabled = enabled;
    button_pgdown.hidden(!enabled);
    if (enabled) {
        const char* label = offset + displayed_max < menu_items.size() ? "NEXT >" : "LAST >";
        if (button_pgdown.text() != label) button_pgdown.set_text(label);
    }
}

void BtnGridView::clear() {
    // clear vector, not using swap since it's causing capture to glitch/fault
    menu_items.clear();

    // TODO(u-foka): Clean up my mess, move this somewhere to clear memory when the view is not visible, but not to be confused with clearing the menu items...
    for (auto& item : menu_item_views) {
        if (parent() && item->has_focus()) item->blur();
        remove_child(item.get());
    }

    // clear vector, not using swap since it's causing capture to glitch/fault
    menu_item_views.clear();
}

void BtnGridView::add_items(std::initializer_list<GridItem> new_items, bool inhibit_update) {
    for (const auto& item : new_items) {
        if (!blacklisted_app(item))
            menu_items.push_back(item);
    }

    if (!inhibit_update) {
        update_items();
    }
}

void BtnGridView::add_item(const GridItem& new_item, bool inhibit_update) {
    if (!blacklisted_app(new_item)) {
        menu_items.push_back(new_item);
        if (!inhibit_update) {
            update_items();
        }
    }
}

void BtnGridView::insert_item(const GridItem& new_item, size_t position, bool inhibit_update) {
    if (!blacklisted_app(new_item)) {
        if (position < menu_items.size()) {
            auto pos_iter = menu_items.begin() + position;
            menu_items.insert(pos_iter, new_item);
        } else {
            menu_items.push_back(new_item);
        }

        if (!inhibit_update) {
            update_items();
        }
    }
}

void BtnGridView::show_hide_arrows() {
    const bool has_pages = show_arrows && displayed_max && menu_items.size() > displayed_max;
    set_arrow_up_enabled(has_pages && highlighted_item > 0);
    set_arrow_down_enabled(has_pages && highlighted_item + 1 < menu_items.size());
}

void BtnGridView::reload_items() {
    menu_items.clear();
    on_populate();
    set_highlighted(highlighted_item, true);
    show_hide_arrows();

    set_dirty();  // Redraw the now potentially empty space as well
}

void BtnGridView::update_items() {
    size_t i = 0;

    Color bg_color = portapack::persistent_memory::menu_color();

    for (auto& item : menu_item_views) {
        if ((i + offset) >= menu_items.size()) {
            item->hidden(true);
            item->set_text(" ");
            item->set_bitmap(nullptr);
            item->on_select = []() {};
            item->set_dirty();
        } else {
            // Assign item data to NewButtons according to offset
            item->hidden(false);
            item->set_text(menu_items[i + offset].text);
            item->set_bitmap(menu_items[i + offset].bitmap);
            item->set_color(menu_items[i + offset].color.v == bg_color.v ? Theme::chrome().text : menu_items[i + offset].color);
            item->set_bg_color(bg_color);
            item->on_select = menu_items[i + offset].on_select;
            item->set_dirty();
        }

        i++;
    }
}

NewButton* BtnGridView::item_view(size_t index) const {
    return menu_item_views[index].get();
}

void BtnGridView::show_arrows_enabled(bool enabled) {
    if (show_arrows == enabled) return;
    show_arrows = enabled;
    if (enabled) {
        add_child(&button_pgup);
        add_child(&button_pgdown);
    } else {
        set_arrow_up_enabled(false);
        set_arrow_down_enabled(false);
        remove_child(&button_pgup);
        remove_child(&button_pgdown);
    }
    set_parent_rect(parent_rect());
}

// Keep the same column assignment when the last visible row is incomplete.
static size_t last_grid_offset(size_t count, size_t capacity, size_t columns) {
    if (!capacity || count <= capacity) return 0;
    return ((count - capacity - 1) / columns + 1) * columns;
}

bool BtnGridView::set_highlighted(int32_t new_value, bool force_update) {
    const size_t item_count = menu_items.size();

    if (item_count == 0) {
        highlighted_item = 0;
        offset = 0;
        show_hide_arrows();
        if (force_update) update_items();
        if (drawn()) {
            for (const auto& item : menu_item_views) {
                if (item->has_focus()) {
                    focus();
                    break;
                }
            }
        }
        return false;
    }
    if (new_value < 0 || !displayed_max)
        return false;

    highlighted_item = std::min(static_cast<size_t>(new_value), item_count - 1);
    const size_t previous_offset = offset;

    if (highlighted_item < offset) {
        offset = (highlighted_item / rows_) * rows_;
    } else if (highlighted_item - offset >= displayed_max) {
        offset = (highlighted_item / rows_ + 1) * rows_ - displayed_max;
    }
    offset = std::min(offset, last_grid_offset(item_count, displayed_max, rows_));

    if (offset != previous_offset || force_update) {
        update_items();
        // Hidden empty cells on the final row no longer paint their backgrounds.
        if (offset + displayed_max > item_count) set_dirty();
    }

    if (drawn()) {
        size_t idx = highlighted_item - offset;
        if (idx < menu_item_views.size())
            item_view(idx)->focus();
    }

    show_hide_arrows();
    return true;
}

uint32_t BtnGridView::highlighted_index() {
    return highlighted_item;
}

void BtnGridView::on_focus() {
    if (!menu_items.empty()) {
        size_t idx = highlighted_item - offset;
        if (idx < menu_item_views.size())
            item_view(idx)->focus();
    }
}

void BtnGridView::on_blur() {
#if 0
        if (!keep_highlight)
            item_view(highlighted_item - offset)->unhighlight();
#endif
}

void BtnGridView::on_show() {
    View::on_show();

    sd_card_status_signal_token = sd_card::status_signal += [this](const sd_card::Status /*status*/) {
        this->reload_items();
    };

    // A visibility change can show this view again without a resize.
    if (menu_item_views.empty() && displayed_max)
        set_parent_rect(parent_rect());
    reload_items();
}

void BtnGridView::on_hide() {
    sd_card::status_signal -= sd_card_status_signal_token;

    View::on_hide();
    clear();
    set_arrow_up_enabled(false);
    set_arrow_down_enabled(false);
}

bool BtnGridView::on_key(const KeyEvent key) {
    switch (key) {
        case KeyEvent::Up:
            return set_highlighted(highlighted_item - rows_);

        case KeyEvent::Down:
            return set_highlighted(highlighted_item + rows_);

        case KeyEvent::Right:
            return set_highlighted(highlighted_item + 1);

        case KeyEvent::Left:
            return set_highlighted(highlighted_item - 1);

        case KeyEvent::Select:
            if (displayed_max && !menu_items.empty() && highlighted_item < menu_items.size()) {
                if (menu_items[highlighted_item].on_select) {
                    menu_items[highlighted_item].on_select();
                }
            }
            return true;

        default:
            return false;
    }
}

bool BtnGridView::on_encoder(const EncoderEvent event) {
    const auto index = static_cast<int64_t>(highlighted_item) + event;
    return set_highlighted(std::clamp<int64_t>(index, 0, INT32_MAX));
}

/* BlackList ******************************************************/

std::string blacklist_data{};

void load_blacklist() {
    File f;
    auto error = f.open(BLACKLIST);
    if (error)
        return;
    // Resize string to fit file + 2 commas, filling it with commas by default
    blacklist_data.assign(f.size() + 2, ',');
    // Read directly into the string's buffer (offset by 1 to leave the first comma)
    if (f.read(blacklist_data.data() + 1, f.size())) {
        // Replace any CR/LF characters with commas
        for (char& c : blacklist_data) {
            if (c == '\r' || c == '\n') {
                c = ',';
            }
        }
    } else {
        blacklist_data.clear();  // Clear if read fails
    }
}

bool BtnGridView::blacklisted_app(GridItem new_item) {
    std::string app_name = "," + new_item.text + ",";
    if (blacklist_data.size() < app_name.size())
        return false;

    return blacklist_data.find(app_name) != std::string::npos;
}

void BtnGridView::page_up() {
    if (!arrow_up_enabled || menu_items.empty() || !displayed_max) return;

    const size_t new_offset = offset > displayed_max ? offset - displayed_max : 0;
    if (new_offset == offset) {
        set_highlighted(0);
        return;
    }

    offset = new_offset;
    const size_t last_on_page = std::min(offset + displayed_max, menu_items.size()) - 1;
    set_highlighted(std::min(highlighted_item, last_on_page), true);
    set_dirty();
}

void BtnGridView::page_down() {
    if (!arrow_down_enabled || menu_items.empty() || !displayed_max) return;

    const size_t new_offset = std::min(offset + displayed_max,
                                       last_grid_offset(menu_items.size(), displayed_max, rows_));
    if (new_offset == offset) {
        set_highlighted(static_cast<int32_t>(menu_items.size() - 1));
        return;
    }

    offset = new_offset;
    set_highlighted(std::max(highlighted_item, offset), true);
    set_dirty();
}

} /* namespace ui */
