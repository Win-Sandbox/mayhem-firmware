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
#include "ui_panels.hpp"
#include "ui_app_menu.hpp"
#include "image_read.hpp"
#include "ui_navigation.hpp"
#include "sd_card.hpp"
#include "string_format.hpp"
#include "ui_font_fixed_5x8.hpp"
#include "ui_font_fixed_8x16.hpp"

#include <algorithm>
#include <cstring>

namespace ui {

namespace {

std::string blacklist_data{};

void load_blacklist() {
    blacklist_data.clear();
    if (sd_card::status() != sd_card::Status::Mounted) return;
    File f;
    if (f.open(BLACKLIST)) return;
    // A few hundred app names fit in 4 KiB. Bound allocations on the M0.
    const auto size = f.size();
    if (!size || size > 4096) return;
    blacklist_data.assign(size + 2, ',');
    if (!read_image_exact(f, blacklist_data.data() + 1, size)) {
        blacklist_data.clear();
        return;
    }
    for (char& c : blacklist_data)
        if (c == '\r' || c == '\n') c = ',';
}

bool blacklisted_app(const GridItem& item) {
    if (blacklist_data.empty() || item.text.empty()) return false;
    const std::string_view list{blacklist_data};
    size_t at = 0;
    while ((at = list.find(item.text, at)) != std::string_view::npos) {
        const size_t end = at + item.text.size();
        if (at && list[at - 1] == ',' && end < list.size() && list[end] == ',') return true;
        ++at;
    }
    return false;
}

constexpr int gutter = 6;
constexpr int footer = UI_POS_HEIGHT(1) + 8;

// Only the focused cell can animate. No widget pointers survive navigation.
struct FocusSweep {
    Rect cell{};
    Point trace_origin{};
    systime_t last_sync{};
    uint8_t frame{};
    bool home{};
    bool cancelled{};
};
FocusSweep sweep{};

void trace(Painter& p, Point origin, Color ink, int start = 0, int count = 36) {
    static constexpr int8_t wave[] = {
        0, 0, -1, -2, -2, -1, 1, 3, 4, 4, 2, -1, -4, -6, -7, -7, -5, -2,
        2, 5, 7, 7, 6, 4, 1, -2, -4, -4, -3, -1, 1, 2, 2, 1, 0, 0};
    for (int i = start; i < std::min<int>(start + count, std::size(wave)); ++i) {
        const int prev = i ? wave[i - 1] : 0;
        const int y = wave[i];
        p.draw_vline({origin.x() + i, origin.y() + std::min(prev, y)}, 1 + std::abs(y - prev), ink);
    }
}

Color menu_background() {
    const auto saved = portapack::persistent_memory::menu_color();
    // Follow the new surface on upgrades without rewriting saved preferences.
    if (Theme::id() == Theme::NextorixAmber && saved.v == Color{11, 13, 16}.v)
        return Theme::chrome().surface;
    return saved;
}

void paint_cell(Painter& p, Rect r, const GridItem& item, bool home, bool last, bool focus, bool pressed) {
    const auto& c = Theme::chrome();
    const bool active = focus || pressed;
    const Color fill = pressed ? c.accent_bright : focus ? c.accent
                                                         : menu_background();
    const bool dark_ink = active || Color{fill}.to_greyscale() > 145;
    const Color text = dark_ink ? Color::black() : c.text;
    const Color dim = dark_ink ? Color::RGB(0x36220e) : c.text_dim;
    const int x = r.left(), mid = r.top() + r.height() / 2;
    const int pad = home && r.width() >= 140 ? 12 : 5;
    const int icon_x = x + (home ? pad : 19);
    const int label_x = icon_x + (item.bitmap ? 22 : 0);
    const int label_y = mid - (home ? 14 : 8);
    const int right = r.right() - pad;
    const std::string_view detail = item.detail ? item.detail : "";
    std::string_view label = item.text;
    if (label == "..") label = "Back";
    if (label == "Radiosnde") label = "Radiosonde";
    if (detail == "TX" && label == "POCSG TX") label = "POCSAG";
    if (detail == "TX" && label == "ADSB-TX") label = "ADS-B";
    if (!home && label.size() > 3) {
        // Display the mode just once. Keep the original name for AppManager.
        const auto suffix = label.substr(label.size() - 3);
        if ((detail == "RX" && (suffix == " RX" || suffix == " Rx")) ||
            (detail == "TX" && (suffix == " TX" || suffix == " Tx")))
            label.remove_suffix(3);
    }
    const int space = right - label_x - (home ? 0 : detail.empty() ? 16
                                                                   : 36);
    label = label.substr(0, std::max(0, space) / UI_POS_DEFAULT_WIDTH);
    const Rect label_box{label_x, label_y, UI_POS_WIDTH(label.size()), UI_POS_HEIGHT(1)};
    const auto sub = home ? detail.substr(0, std::max(0, space) / 5) : std::string_view{};
    const Rect badge_box{right - 32, mid - 10, 32, 20};
    // All glyphs, bitmaps and tags below are opaque. Don't first paint a
    // second layer of background under them. An ESC shortens the text.
    const Rect holes[]{
        label.find('\x1b') == std::string_view::npos ? label_box : Rect{},
        item.bitmap ? Rect{{icon_x, mid - item.bitmap->size.height() / 2}, item.bitmap->size} : Rect{},
        home             ? Rect{label_x, mid + 4, static_cast<int>(sub.size()) * 5, 8}
        : detail.empty() ? Rect{right - 12, mid - 8, 8, 16}
                         : badge_box};
    fill_except(p, {x, r.top(), r.width(), r.height() - 1}, holes, std::size(holes), fill);
    p.draw_hline({x, r.bottom() - 1}, r.width(), c.border_muted);
    if (home) {
        // Each column owns its trailing separator, so focus changes are local.
        p.draw_vline({r.right() - 1, r.top()}, r.height() - 1, c.border_muted);
        p.draw_string({label_x, mid + 4}, font::fixed_5x8, dim, fill, sub);
    } else {
        // A branch per entry, ending at the last visible row.
        const Color rail = dark_ink ? text : c.border;
        p.draw_vline({x + 7, r.top()}, last ? mid - r.top() + 1 : r.height(), rail);
        p.draw_hline({x + 8, mid}, 6, rail);
        if (!detail.empty()) {
            const bool warning = detail == "TX" || detail == "VER";
            const Color ink = warning ? c.alert : detail == "RX" ? c.ok
                                                                 : c.accent_bright;
            const Color badge = active ? Color::black() : c.canvas;
            const int width = UI_POS_WIDTH(detail.size());
            const Rect tag{badge_box.left() + (32 - width) / 2, mid - 8, width, 16};
            p.fill_rectangle_except(badge_box, tag, badge);
            p.draw_string(tag.location(), font::fixed_8x16, ink, badge, detail);
        } else {
            p.draw_string({right - 12, mid - 8}, font::fixed_8x16, dim, fill, ">");
        }
    }

    if (item.bitmap) {
        Color ink = item.color;
        if (home || Theme::id() == Theme::NextorixAmber) {
            const bool alert = ink.v == Color::red().v || ink.v == c.alert.v;
            ink = alert ? c.alert : c.accent_bright;
        }
        if (dark_ink || ink.v == fill.v) ink = text;
        p.draw_bitmap({icon_x, mid - item.bitmap->size.height() / 2}, *item.bitmap, ink, fill);
    }
    p.draw_string(label_box.location(), font::fixed_8x16, text, fill, label);
}

}  // namespace

// A tapered glint on the upper edge, a return stroke on the lower edge,
// and a pulse on the home trace. Only restore the previous strokes. The
// normal widget pass runs immediately afterwards and takes precedence.
void BtnGridView::animate_focus(Painter& p) {
    if (!sweep.frame) return;
    const auto& c = Theme::chrome();
    const auto& r = sweep.cell;
    const int left = r.left() + (sweep.home ? 1 : 10);
    const int w = r.right() - left - 2;
    const int length = w / 4;
    const int core = length / 3;
    const auto draw = [&](int step, bool erase) {
        const int shift = app_menu::sweep_offset(w - length, step);
        const int x = left + shift;
        const auto ink = erase ? c.accent : c.accent_bright;
        p.draw_hline({x, r.top()}, length, ink);
        p.draw_hline({x + core, r.top() + 1}, core, ink);
        if (!erase) p.draw_hline({x + core, r.top()}, core, c.text);
        p.draw_hline({left + w - core - shift, r.bottom() - 2}, core, ink);
        if (sweep.home) trace(p, sweep.trace_origin, erase ? c.accent : c.text, 4 * step, 4);
    };
    const int step = sweep.frame - 1;
    if (step) draw(step - 1, true);
    const auto now = chTimeNow();
    // If a frame ran long, leave the control in its settled state immediately.
    if (!sweep.cancelled && step < app_menu::sweep_frames && now - sweep.last_sync <= MS2ST(48)) {
        sweep.last_sync = now;
        draw(step, false);
        ++sweep.frame;
    } else {
        sweep.frame = 0;
    }
}

// Store a slot rather than a pointer into the vector. Repagination and SD
// reloads can replace every item while the cell widgets stay attached.
class BtnGridView::Cell final : public Widget {
   public:
    Cell() { set_focusable(true); }
    void set_slot(size_t slot) { slot_ = slot; }

    void paint(Painter& painter) override {
        auto& grid = owner();
        const size_t index = grid.offset + slot_;
        if (index >= grid.item_count()) return;
        paint_cell(painter, screen_rect(), grid.menu_items[index], grid.is_home(),
                   index + 1 == grid.item_count() || slot_ + 1 == grid.cell_count_,
                   has_focus(), highlighted());
        if (has_focus() && Theme::id() == Theme::NextorixAmber) {
            sweep.cell = screen_rect();
            sweep.home = grid.is_home();
            sweep.last_sync = chTimeNow();
            sweep.frame = highlighted() ? 0 : 1;
            sweep.cancelled = false;
        }
    }

    void on_blur() override { sweep.cancelled = true; }

    void getAccessibilityText(std::string& result) override {
        auto& grid = owner();
        if (grid.offset + slot_ >= grid.item_count()) return;
        const auto& item = grid.menu_items[grid.offset + slot_];
        result = item.text;
        if (item.detail) {
            result += ' ';
            result += item.detail;
        }
    }
    void getWidgetName(std::string& result) override { result = "NewButton"; }

    void on_focus() override {
        auto& grid = owner();
        if (grid.offset + slot_ < grid.item_count())
            grid.highlighted_item = grid.offset + slot_;
    }

    bool on_touch(TouchEvent event) override {
        if (event.type == TouchEvent::Type::Start) {
            sweep.cancelled = true;
            start_ = event.point;
            dragged_ = false;
            focus();
            set_highlighted(true);
            set_dirty();
        } else if (highlighted()) {
            if (event.type == TouchEvent::Type::Move) {
                const auto delta = event.point - start_;
                const int page = app_menu::swipe_page(delta.x(), delta.y(), size().width());
                if (!page && screen_rect().contains(event.point)) {
                    if (std::abs(delta.x()) > 12 || std::abs(delta.y()) > 12) dragged_ = true;
                    return true;
                }
                // Disarm before changing the page. Never launch on release.
                set_highlighted(false);
                set_dirty();
                if (page && !owner().is_home()) owner().change_page(page);
            } else if (event.type == TouchEvent::Type::End) {
                set_highlighted(false);
                set_dirty();
                if (!dragged_ && has_focus()) owner().select();
            }
        }
        return true;
    }

   private:
    Point start_{};
    bool dragged_{};
    size_t slot_{};
    BtnGridView& owner() { return *static_cast<BtnGridView*>(parent()); }
};

BtnGridView::BtnGridView(NavigationView& nav, Layout layout)
    : nav_{nav}, layout_{layout} {
    set_opaque();
    set_focusable(true);
    if (!is_home()) {
        button_pgup.set_focusable(false);
        button_pgdown.set_focusable(false);
        button_pgup.on_select = [this](Button&) {
            if (!change_page(-1)) nav_.pop();
        };
        button_pgdown.on_select = [this](Button&) {
            if (!change_page(1) && layout_ == Layout::Category)
                nav_.start_app_search();
        };
        add_children({&button_pgup, &button_pgdown});
    }
}

BtnGridView::~BtnGridView() = default;

void BtnGridView::set_parent_rect(Rect rect) {
    View::set_parent_rect(rect);
    if (drawn()) layout();
}

void BtnGridView::layout() {
    const int width = size().width(), height = size().height();
    const int top = is_home() ? 22 : 8;
    const int bottom = is_home() ? 8 : footer + 8;
    const int available = std::max(0, height - top - bottom);
    const int columns = is_home() ? 2 : 1;
    // Fit up to ten 26px rows on the small screen. For longer lists spread
    // the rows evenly across pages instead of leaving a lone item at the end.
    const int limit = available / (height > 400 ? 30 : 26);
    const int rows = is_home() ? 6 : app_menu::rows_per_page(item_count(), limit);
    const int content = is_home() ? available : std::min(available, rows * (height > 400 ? 58 : 48));
    const size_t capacity = width >= 220 && content >= rows * 26 ? rows * columns : 0;
    const int button_width = width / 3;
    if (!is_home()) {
        button_pgup.set_parent_rect({0, height - footer, button_width, footer});
        button_pgdown.set_parent_rect({width - button_width, height - footer, button_width, footer});
    }
    if (cell_count_ != capacity) {
        release_cells();
        if (capacity) {
            children_.reserve(capacity + (is_home() ? 0 : 2));
            cells_ = std::make_unique<Cell[]>(capacity);
            cell_count_ = capacity;
            for (size_t i = 0; i < capacity; ++i) {
                cells_[i].set_slot(i);
                add_child(&cells_[i]);
            }
        }
    }
    for (size_t i = 0; i < capacity; ++i) {
        const int row = i / columns;
        const int w = (width - 2 * gutter) / columns;
        const int y = row * content / rows;
        const int h = (row + 1) * content / rows - y;
        cells_[i].set_parent_rect({gutter + static_cast<int>(i % columns) * w, top + y, w, h});
    }
    set_highlighted(highlighted_item, true);
}

void BtnGridView::paint(Painter& p) {
    const auto r = screen_rect();
    const auto& c = Theme::chrome();
    const int x = r.left(), y = r.top(), w = r.width();
    const int top = is_home() ? 11 : 4;
    const int bottom = is_home() ? 4 : footer + 4;
    // The visible cells are opaque. Clear only the margins and unoccupied rows.
    const size_t visible = std::min(cell_count_, item_count() - offset);
    Rect occupied{};
    if (visible) {
        const auto first = cells_[0].screen_rect();
        const auto last = cells_[visible - 1].screen_rect();
        occupied = {first.left(), first.top(), first.width() * (is_home() ? 2 : 1), last.bottom() - first.top()};
        if (is_home() && (visible & 1))
            p.fill_rectangle({last.right(), last.top(), last.width(), last.height()}, c.canvas);
    }
    p.fill_rectangle_except(r, occupied, c.canvas);
    draw_rounded_frame(p, {x + 2, y + top, w - 4, r.height() - top - bottom}, c.border);
    if (w < 220 || r.height() < 40) return;
    if (!visible) {
        p.draw_string({r.center().x() - UI_POS_WIDTH(15) / 2, r.center().y() - 8},
                      font::fixed_8x16, c.text_dim, c.canvas, "No visible apps");
    }
    if (is_home()) {
        p.draw_string({x + 12, y + 3}, font::fixed_8x16, c.accent, c.canvas, " >_ ");
        p.draw_string({x + 44, y + 3}, font::fixed_8x16, c.text, c.canvas, "NEXTORIX ");
        // Keep the same build identifier as the boot screen, leaving the
        // bottom bar free for a discoverable search action.
        constexpr std::string_view version{VERSION_STRING};
        constexpr auto build = version.substr(version.size() > 8 ? version.size() - 8 : 0);
        p.fill_rectangle({r.right() - 104, y + 3, 92, 16}, c.canvas);
        sweep.trace_origin = {r.right() - 101, y + top};
        trace(p, sweep.trace_origin, c.accent);
        p.draw_string({r.right() - 57, y + 7}, font::fixed_5x8, c.text_dim, c.canvas, build);
    } else if (cell_count_) {
        const size_t count = cell_count_;
        const auto pages = (item_count() + count - 1) / count;
        const size_t entries = item_count() - (menu_items.front().text == ".." ? 1 : 0);
        const auto label = pages > 1 ? to_string_dec_uint(offset / count + 1) + " / " + to_string_dec_uint(pages)
                                     : to_string_dec_uint(entries) + (entries == 1 ? " item" : " items");
        p.draw_string({x + (w - UI_POS_WIDTH(label.size())) / 2, r.bottom() - footer + 4},
                      font::fixed_8x16, c.text_dim, c.canvas, label);
    }
}

void BtnGridView::add_items(std::initializer_list<GridItem> items) {
    if (items.size() > 1) menu_items.reserve(menu_items.size() + items.size());
    for (const auto& item : items) add_item(item);
}

void BtnGridView::add_item(GridItem item) {
    if (!blacklisted_app(item)) menu_items.push_back(std::move(item));
}

void BtnGridView::insert_item(GridItem item, size_t position) {
    if (!blacklisted_app(item))
        menu_items.insert(menu_items.begin() + std::min(position, item_count()), std::move(item));
}

void BtnGridView::sort_apps(size_t first) {
    // Group RX, TRX and TX in that order. Keep the optional Back row pinned.
    std::sort(menu_items.begin() + first, menu_items.end(), [](const auto& a, const auto& b) {
        const int mode = strcmp(a.detail ? a.detail : "Tool", b.detail ? b.detail : "Tool");
        return mode ? mode < 0 : a.text < b.text;
    });
}

void BtnGridView::reload_items() {
    app_menu::menu_start = chTimeNow();
    app_menu::awaiting_paint = true;
    menu_items.clear();
    // The previous view may have edited visibility, or the card may have changed.
    load_blacklist();
    on_populate();
    layout();
}

void BtnGridView::update_items() {
    for (size_t i = 0; i < cell_count_; ++i) {
        auto& cell = cells_[i];
        cell.hidden(offset + i >= item_count());
        cell.set_highlighted(false);  // Cancel touches if the SD card or page changed.
    }
    if (!is_home()) {
        const bool more = offset + cell_count_ < item_count();
        button_pgup.set_text(offset ? "< Prev" : "< Back");
        button_pgdown.set_text(more ? "Next >" : "Find app");
        button_pgdown.hidden(!more && layout_ != Layout::Category);
    }
    set_dirty();
}

bool BtnGridView::set_highlighted(int32_t index, bool refresh) {
    const size_t count = cell_count_;
    if (!count || !item_count()) {
        highlighted_item = offset = 0;
        update_items();
        if (drawn()) focus();
        return false;
    }
    if (index < 0) return false;
    highlighted_item = std::min(static_cast<size_t>(index), item_count() - 1);
    const size_t next = highlighted_item / count * count;
    if (offset != next || refresh) {
        offset = next;
        update_items();
    }
    on_focus();
    return true;
}

void BtnGridView::on_focus() {
    const size_t slot = highlighted_item - offset;
    if (highlighted_item < item_count() && slot < cell_count_)
        cells_[slot].focus();
}

void BtnGridView::on_show() {
    View::on_show();
    sd_card_status_signal_token = sd_card::status_signal += [this](const sd_card::Status) {
        reload_items();
    };
    reload_items();
}

void BtnGridView::on_hide() {
    sweep.frame = 0;
    sd_card::status_signal -= sd_card_status_signal_token;
    View::on_hide();
    release_cells();
    menu_items.clear();
}

void BtnGridView::release_cells() {
    while (cell_count_) {
        auto& cell = cells_[--cell_count_];
        if (parent() && cell.has_focus()) cell.blur();
        remove_child(&cell);
    }
    cells_.reset();
}

void BtnGridView::select() {
    if (highlighted_item >= item_count()) return;
    // Pushing another view clears menu_items in on_hide(). Keep the callback
    // and its captures alive until it returns, including failed launches.
    auto action = menu_items[highlighted_item].on_select;
    if (action) action();
}

bool BtnGridView::change_page(int direction) {
    const size_t count = cell_count_;
    if (!count || (direction < 0 ? !offset : offset + count >= item_count())) return false;
    return set_highlighted(direction < 0 ? offset - count : offset + count);
}

bool BtnGridView::on_key(KeyEvent key) {
    const int index = highlighted_item;
    switch (key) {
        case KeyEvent::Up:
            return set_highlighted(index - (is_home() ? 2 : 1));
        case KeyEvent::Down:
            return set_highlighted(index + (is_home() ? 2 : 1));
        case KeyEvent::Right:
            return is_home() ? set_highlighted(index + 1) : change_page(1);
        case KeyEvent::Left:
            return is_home() ? set_highlighted(index - 1) : change_page(-1);
        case KeyEvent::Select:
            select();
            return true;
        default:
            return false;
    }
}

bool BtnGridView::on_keyboard(KeyboardEvent key) {
    if (key != 32 && key != 10) return false;
    select();
    return true;
}

bool BtnGridView::on_encoder(EncoderEvent event) {
    const auto index = static_cast<int64_t>(highlighted_item) + event;
    return set_highlighted(std::clamp<int64_t>(index, 0, INT32_MAX));
}

} /* namespace ui */
