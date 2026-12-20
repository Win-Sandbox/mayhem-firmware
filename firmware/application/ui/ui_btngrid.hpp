/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2019 Elia Yehuda (z4ziggy)
 * Copyright (C) 2024 u-foka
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

#ifndef __UI_BTNGRID_H__
#define __UI_BTNGRID_H__

#include "ui.hpp"
#include "ui_widget.hpp"
#include "ui_painter.hpp"
#include "bitmap.hpp"
#include "signal.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// file used for listing apps to hide from menu
#define BLACKLIST u"/SETTINGS/blacklist"

namespace ui {

class NavigationView;

struct GridItem {
    std::string text;
    ui::Color color;
    const Bitmap* bitmap;
    std::function<void(void)> on_select;
    const char* detail{};  // Static home subtitle or app mode.
};

class BtnGridView : public View {
   public:
    enum class Layout { Home,
                        Category,
                        List };
    explicit BtnGridView(NavigationView& nav, Layout layout = Layout::List);
    ~BtnGridView();

    // Populated as a batch. Only the current page needs widgets.
    void add_items(std::initializer_list<GridItem> new_items);
    void add_item(GridItem new_item);
    void insert_item(GridItem new_item, size_t position);
    size_t item_count() const { return menu_items.size(); }
    void sort_apps(size_t first);

    void set_parent_rect(Rect new_parent_rect) override;
    void paint(Painter& painter) override;
    static void animate_focus(Painter& painter);
    void on_focus() override;
    void on_show() override;
    void on_hide() override;
    bool on_key(KeyEvent event) override;
    bool on_keyboard(KeyboardEvent event) override;
    bool on_encoder(EncoderEvent event) override;

   protected:
    NavigationView& nav_;
    virtual void on_populate() = 0;

   private:
    class Cell;
    const Layout layout_;
    bool is_home() const { return layout_ == Layout::Home; }
    std::vector<GridItem> menu_items{};
    // One allocation per visible page. Attached cells must never move.
    std::unique_ptr<Cell[]> cells_{};
    size_t cell_count_{0};
    Button button_pgup{{}, "< Prev"};
    Button button_pgdown{{}, "Next >"};
    size_t highlighted_item{0};
    size_t offset{0};
    SignalToken sd_card_status_signal_token{};

    void release_cells();
    void layout();
    void reload_items();
    void update_items();
    bool set_highlighted(int32_t index, bool refresh = false);
    bool change_page(int direction);
    void select();
};

} /* namespace ui */

#endif /*__UI_BTNGRID_H__*/
