/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2025 RocketGod
 * Copyright (C) 2025 HTotoo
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

#include "ui_widget.hpp"
#include "ui_painter.hpp"
#include "bitmap.hpp"
#include "portapack.hpp"

#include <cstdint>
#include <cstddef>
#include <algorithm>

#include "chprintf.h"
#include "irq_controls.hpp"
#include "i2cdevmanager.hpp"
#include "string_format.hpp"
#include "usb_serial_device_to_host.h"
#include "rtc_time.hpp"
#include "battery.hpp"

using namespace portapack;
using namespace rtc_time;

namespace ui {

static bool ui_dirty = true;

void dirty_set() {
    ui_dirty = true;
}

void dirty_clear() {
    ui_dirty = false;
}

bool is_dirty() {
    return ui_dirty;
}

namespace {

// Fonts are fixed width: same numbers as Font::size_of() without copying the string.
Size fixed_text_size(const Font& font, size_t length) {
    return {static_cast<int>(length) * font.char_width(), length ? font.line_height() : 0};
}

// Glyphs Painter::draw_string() prints for `text`: an ESC and the byte after it print nothing.
size_t printed_length(std::string_view text) {
    size_t n = 0;
    bool escape = false;
    for (const char c : text) {
        if (escape)
            escape = false;
        else if (c == '\x1B')
            escape = true;
        else
            n++;
    }
    return n;
}

// Area that Painter::draw_string(p, font, ..., text) covers.
Rect printed_rect(Point p, const Font& font, std::string_view text) {
    const size_t n = printed_length(text);
    return {p, {static_cast<int>(n) * font.char_width(), n ? font.line_height() : 0}};
}

// Apps mark TX/danger controls with the theme's red style.
bool is_alert_color(Color c) {
    return (c.v == Theme::chrome().alert.v) ||
           (c.v == Theme::getInstance()->fg_red->foreground.v) ||
           (c.v == Theme::getInstance()->error_dark->foreground.v);
}

Color accent_for(const Style& s) {
    return is_alert_color(s.foreground) ? Theme::chrome().alert : Theme::chrome().accent;
}

// A widget has its own style when style() resolves to a different object than its parent's.
bool has_own_style(const Widget& w) {
    const Widget* const p = w.parent();
    return p && (&w.style() != &p->style());
}

// Label colour of controls that paint their own fill: an explicitly set style keeps its
// foreground (apps use it as a state flag), an inherited one gives the theme text colour.
Color normal_foreground(const Widget& w) {
    return has_own_style(w) ? w.style().foreground : Theme::chrome().text;
}

// Inactive controls (text_off, or the fg_dark style apps use for it) get a muted resting frame.
bool is_inactive_color(Color c) {
    return (c.v == Theme::chrome().text_off.v) || (c.v == Theme::getInstance()->fg_dark->foreground.v);
}

// Value style of a focused single-row field.
Style focused_field_style(const Font& font) {
    return {.font = font, .background = Theme::chrome().canvas, .foreground = Theme::chrome().accent};
}

// The first and last rows of every fixed_8x16 and fixed_5x8 glyph cell are blank.
bool row_clears(int row, const Rect& content, bool text_cell) {
    if (row < content.top() || row >= content.bottom()) return true;
    return text_cell && (row == content.top() || row == content.bottom() - 1);
}

// True when a 1px frame on r does not touch the ink of `content`.
bool frame_clears(const Rect& r, const Rect& content, bool text_cell) {
    if (content.is_empty()) return true;
    if (content.left() <= r.left() || content.right() >= r.right()) return false;
    return row_clears(r.top(), content, text_cell) && row_clears(r.bottom() - 1, content, text_cell);
}

// True when a 2px left bar in `inner` keeps at least 1px clear of `content`.
bool bar_clears(const Rect& inner, const Rect& content) {
    return content.is_empty() || (content.left() >= inner.left() + 3);
}

// 1px marker line on the bottom row of r: focused single-row fields.
void paint_underline(Painter& painter, const Rect& r, Color c) {
    painter.draw_hline({r.left(), r.bottom() - 1}, r.width(), c);
}

// Area of r inside the optional 1px frame. A focused control also gets the 2px accent bar on the left
// of that area (only where it keeps clear of the content cells a and b); what is left is returned.
Rect focus_body(Painter& painter, const Rect& r, bool frame, bool focused, Color accent, const Rect& a, const Rect& b) {
    const Rect inner = frame ? Rect{r.left() + 1, r.top() + 1, r.width() - 2, r.height() - 2} : r;
    if (!focused || (inner.width() <= 2) || !bar_clears(inner, a) || !bar_clears(inner, b)) return inner;
    painter.draw_focus_bar(inner, accent);
    return {inner.left() + 2, inner.top(), inner.width() - 2, inner.height()};
}

// Resting frame colour of a button: accent when focused, muted for inactive labels.
Color frame_color(bool focused, Color accent, Color label) {
    return focused ? accent : (is_inactive_color(label) ? Theme::chrome().border_muted : Theme::chrome().border);
}

// Button and ButtonWithEncoder.
void paint_text_button(Painter& painter, Widget& w, const std::string& text) {
    const auto r = w.screen_rect();
    const Style& s = w.style();
    const auto& chrome = Theme::chrome();
    const bool pressed = w.highlighted();
    const bool focused = !pressed && w.has_focus();
    const Color accent = accent_for(s);

    Color fill, fg;
    if (pressed) {
        fill = accent;
        fg = Color::black();
    } else if (focused) {
        // An explicit style colour can carry state (toggles, inactive buttons): keep it unless it
        // would vanish on the fill. Focus shows through the fill, frame and bar.
        fill = chrome.elevated;
        fg = (has_own_style(w) && (s.foreground.v != fill.v)) ? s.foreground : chrome.accent_bright;
    } else {
        fill = chrome.surface;
        fg = normal_foreground(w);
    }

    const Size label_size = fixed_text_size(s.font, text.length());
    const Point label_pos{r.left() + (r.width() - label_size.width()) / 2, r.top() + (r.height() - label_size.height()) / 2};
    const Rect label_cell = printed_rect(label_pos, s.font, text);

    const bool frame = !pressed && (r.height() >= 12) && frame_clears(r, label_cell, true);
    const Rect body = focus_body(painter, r, frame, focused, accent, label_cell, Rect{});
    painter.fill_rectangle_except(body, label_cell, fill);

    const Style label_style{.font = s.font, .background = fill, .foreground = fg};
    painter.draw_string(label_pos, label_style, text);

    // Drawn after the label: a 16px label only shares its blank first/last row with the frame.
    if (frame) painter.draw_frame(r, frame_color(focused, accent, fg));
}

// Writes `value` as at least `width` zero-padded decimal digits; returns the new end.
char* put_dec(char* p, uint32_t value, int width) {
    char digits[10];
    int n = 0;
    do {
        digits[n++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (width-- > n) *p++ = '0';
    while (n > 0) *p++ = digits[--n];
    return p;
}

// LiveDateTime text into buf (at least 32 chars). Consumes one placeholder step when seconds are shown.
size_t format_clock(char* buf, const rtc::RTC& dt, bool hide, bool date, bool seconds, uint16_t& init_delay) {
    char* p = buf;
    if (!hide) {
        if (date) {
            p = put_dec(p, dt.year(), 4);
            *p++ = '-';
            p = put_dec(p, dt.month(), 2);
            *p++ = '-';
            p = put_dec(p, dt.day(), 2);
            *p++ = ' ';
        } else {
            for (int i = 0; i < 11; i++) *p++ = ' ';
        }

        p = put_dec(p, dt.hour(), 2);
        *p++ = ':';
        p = put_dec(p, dt.minute(), 2);

        if (seconds) {
            *p++ = ':';
            if (init_delay == 0) {
                p = put_dec(p, dt.second(), 2);
            } else {
                // Placeholder while the seconds are not updated
                *p++ = 'X';
                *p++ = 'X';
                init_delay--;
            }
        }
    }
    return static_cast<size_t>(p - buf);
}

struct ConsoleKeyword {
    const char* token;
    size_t length;
    bool ok;
};

constexpr ConsoleKeyword console_keywords[] = {
    {"[OK]", 4, true},
    {"[PASS]", 6, true},
    {"[ERR]", 5, false},
    {"[FAIL]", 6, false},
    {"[TX]", 4, false},
};

// Length of the status keyword starting at `pos` (0 if none); its tint goes to `color`.
size_t console_keyword(const std::string& text, size_t pos, Color& color) {
    for (const auto& k : console_keywords) {
        if (text.compare(pos, k.length, k.token) == 0) {
            color = k.ok ? Theme::chrome().ok : Theme::chrome().alert;
            return k.length;
        }
    }
    return 0;
}

} /* namespace */

/* Widget ****************************************************************/

const std::vector<Widget*> Widget::no_children{};

Point Widget::screen_pos() {
    return screen_rect().location();
}

Size Widget::size() const {
    return _parent_rect.size();
}

Rect Widget::screen_rect() const {
    Point pos = _parent_rect.location();
    for (auto* p = parent_; p; p = p->parent_)
        pos += p->_parent_rect.location();
    return {pos, _parent_rect.size()};
}

Rect Widget::parent_rect() const {
    return _parent_rect;
}

void Widget::set_parent_rect(const Rect new_parent_rect) {
    _parent_rect = new_parent_rect;
    set_dirty();
}

Widget* Widget::parent() const {
    return parent_;
}

void Widget::set_parent(Widget* const widget) {
    if (widget == parent_) {
        return;
    }

    if (parent_ && !widget) {
        // A key press, timeout or Start handler can dismiss a view mid-touch.
        // Walk the capture chain while all parent links are still intact.
        if (auto* dispatcher = i2cdev::I2CDevManager::get_event_dispatcher()) {
            for (auto* target = dispatcher->captured_widget; target; target = target->parent()) {
                if (target == this) {
                    dispatcher->captured_widget = nullptr;
                    break;
                }
            }
        }
        // We have a parent, but are losing it. Update drawn status.
        dirty_overlapping_children_in_rect(screen_rect());
        drawn(false);
    }

    if (widget == nullptr)
        on_before_detach();

    parent_ = widget;

    if (widget != nullptr)
        on_after_attach();

    set_dirty();
}

void Widget::set_dirty() {
    flags.dirty = true;
    dirty_set();
}

bool Widget::dirty() const {
    return flags.dirty;
}

void Widget::set_clean() {
    flags.dirty = false;
}

void Widget::hidden(bool hide) {
    if (hide != flags.hidden) {
        flags.hidden = hide;

        // If parent is hidden, either of these is a no-op.
        if (hide) {
            // TODO: Instead of dirtying parent entirely, dirty only children
            // that overlap with this widget.

            // parent()->dirty_overlapping_children_in_rect(parent_rect());

            /* TODO: Notify self and all non-hidden children that they're
             * now effectively hidden?
             */
        } else {
            set_dirty();
            /* TODO: Notify self and all non-hidden children that they're
             * now effectively shown?
             */
        }
    }
}

void Widget::focus() {
    context().focus_manager().set_focus_widget(this);
}

void Widget::on_focus() {
}

void Widget::blur() {
    context().focus_manager().set_focus_widget(nullptr);
}

void Widget::on_blur() {
}

bool Widget::focusable() const {
    return flags.focusable;
}

void Widget::set_focusable(const bool value) {
    flags.focusable = value;
}

bool Widget::has_focus() {
    return (context().focus_manager().focus_widget() == this);
}

bool Widget::on_key(const KeyEvent event) {
    (void)event;
    return false;
}

bool Widget::on_encoder(const EncoderEvent event) {
    (void)event;
    return false;
}

bool Widget::on_touch(const TouchEvent event) {
    (void)event;
    return false;
}
bool Widget::on_keyboard(const KeyboardEvent event) {
    (void)event;
    return false;
}

const std::vector<Widget*>& Widget::children() const {
    return no_children;
}

Context& Widget::context() const {
    chDbgAssert(parent_, "parent_ is null",
                "Check that parent isn't null before deref.");
    return parent()->context();
}

void Widget::set_style(const Style* new_style) {
    if (new_style != style_) {
        style_ = new_style;
        set_dirty();
    }
}

const Style& Widget::style() const {
    for (const Widget* curr = this; curr; curr = curr->parent()) {
        if (curr->style_) return *curr->style_;
    }
    // default style should always be set by SystemView
    return *style_;
}

void Widget::drawn(bool v) {
    if (v != flags.drawn) {
        flags.drawn = v;

        /* TODO: This on_show/on_hide implementation seems inelegant.
         * But I need *some* way to take/configure resources when
         * a widget becomes visible, and reverse the process when the
         * widget becomes invisible, whether the widget (or parent) is
         * hidden, or the widget (or parent) is removed from the tree.
         */
        if (v) {
            on_show();
        } else {
            on_hide();

            // Set all children not drawn too.
            for (const auto child : children()) {
                child->drawn(false);
            }
        }
    }
}

bool Widget::highlighted() const {
    return flags.highlighted;
}

void Widget::set_highlighted(const bool value) {
    flags.highlighted = value;
}

void Widget::dirty_overlapping_children_in_rect(const Rect& child_rect) {
    for (auto child : children()) {
        if (!child_rect.intersect(child->parent_rect()).is_empty()) {
            child->set_dirty();
        }
    }
}

void Widget::getAccessibilityText(std::string& result) {
    result = "";
}
void Widget::getWidgetName(std::string& result) {
    result = "";
}
/* View ******************************************************************/

void View::paint(Painter& painter) {
    painter.fill_rectangle(
        screen_rect(),
        style().background);
}

void View::add_child(Widget* const widget) {
    if (widget) {
        if (widget->parent() == nullptr) {
            widget->set_parent(this);
            children_.push_back(widget);
        }
    }
}

void View::add_children(const std::initializer_list<Widget*> children) {
    for (auto child : children) {
        add_child(child);
    }
}

void View::remove_child(Widget* const widget) {
    if (widget) {
        children_.erase(std::remove(children_.begin(), children_.end(), widget), children_.end());
        widget->set_parent(nullptr);
    }
}

void View::remove_children(const std::vector<Widget*>& children) {
    for (auto child : children) {
        remove_child(child);
    }
}

const std::vector<Widget*>& View::children() const {
    return children_;
}

std::string View::title() const {
    return "";
};

/* OptionTabView *********************************************************/

OptionTabView::OptionTabView(Rect parent_rect) {
    set_parent_rect(parent_rect);

    add_child(&check_enable);
    hidden(true);

    check_enable.on_select = [this](Checkbox&, bool value) {
        enabled = value;
    };
}

void OptionTabView::set_enabled(bool value) {
    check_enable.set_value(value);
}

bool OptionTabView::is_enabled() {
    return check_enable.value();
}

void OptionTabView::set_type(std::string type) {
    check_enable.set_text("Transmit " + type);
}

void OptionTabView::focus() {
    check_enable.focus();
}

/* Rectangle *************************************************************/

Rectangle::Rectangle(
    Color c)
    : Widget{},
      color{c} {
}

Rectangle::Rectangle(
    Rect parent_rect,
    Color c)
    : Widget{parent_rect},
      color{c} {
}

void Rectangle::set_color(const Color c) {
    color = c;
    set_dirty();
}

void Rectangle::set_outline(const bool outline) {
    _outline = outline;
    set_dirty();
}

void Rectangle::paint(Painter& painter) {
    if (!_outline) {
        painter.fill_rectangle(
            screen_rect(),
            color);
    } else {
        painter.draw_rectangle(
            screen_rect(),
            color);
    }
}

/* Text ******************************************************************/

Text::Text(
    Rect parent_rect,
    std::string text)
    : Widget{parent_rect},
      text{std::move(text)} {
}

Text::Text(
    Rect parent_rect)
    : Text{parent_rect, {}} {
}

void Text::set(std::string_view value) {
    if (std::string_view{text} == value) return;
    text = std::string{value};
    set_dirty();
}

std::string Text::get() {
    return text;
}

void Text::getAccessibilityText(std::string& result) {
    result = text;
}
void Text::getWidgetName(std::string& result) {
    result = "Text";
}

void Text::paint(Painter& painter) {
    const auto rect = screen_rect();
    const bool focused = has_focus();
    const Style& s = style();
    const Style default_style = focused ? focused_field_style(s.font) : s;
    const bool underline = focused && (rect.height() >= 16);
    // Glyphs are drawn first; only the pixels they leave uncovered are filled (rows above `bottom`).
    const int bottom = rect.bottom() - (underline ? 1 : 0);
    int filled_to = rect.top();
    const int char_width = default_style.font.char_width();
    const int line_height = default_style.font.line_height();
    const size_t chars_per_line = (char_width == 0) ? 0 : rect.width() / char_width;
    if (line_height != 0 && chars_per_line != 0) {
        size_t lines_capacity = rect.height() / line_height;
        if (lines_capacity == 0) lines_capacity = 1;
        auto text_view = std::string_view{text};
        size_t current_offset = 0;
        // Track the active text color across line breaks
        Color active_color = default_style.foreground;
        for (size_t line_idx = 0; line_idx < lines_capacity; ++line_idx) {
            if (current_offset >= text_view.length()) break;
            size_t scan_offset = current_offset;
            size_t printable_count = 0;
            Color next_color = active_color;  // This will hold the color state as we scan the current chunk
            // Scan forward to find chunk length AND track color changes
            while (scan_offset < text_view.length() && printable_count < chars_per_line) {
                if (text_view[scan_offset] == '\x1B') {
                    scan_offset++;
                    if (scan_offset < text_view.length()) {
                        uint8_t color_idx = text_view[scan_offset];
                        // Mirror the logic from Painter::draw_string
                        if (color_idx < std::size(term_colors)) {
                            next_color = term_colors[color_idx];
                        } else {
                            next_color = active_color;
                        }
                        scan_offset++;
                    }
                } else {
                    scan_offset++;
                    printable_count++;
                }
            }
            size_t chunk_len = scan_offset - current_offset;
            // Create a temporary style for this line, initialized with the carried-over color
            Style line_style = {.font = default_style.font, .background = default_style.background, .foreground = active_color};
            const int line_y = rect.top() + static_cast<int>(line_idx) * line_height;
            const int drawn = painter.draw_string(
                {rect.left(), line_y},
                line_style,
                text_view.substr(current_offset, chunk_len));
            const int band = std::min(line_height, bottom - line_y);
            if (band > 0 && drawn < rect.width()) {
                painter.fill_rectangle({rect.left() + drawn, line_y, rect.width() - drawn, band}, default_style.background);
            }
            filled_to = line_y + line_height;
            current_offset += chunk_len;
            // Carry the final color state of this line into the start of the next line
            active_color = next_color;
        }
    }
    if (bottom > filled_to) {
        painter.fill_rectangle({rect.left(), filled_to, rect.width(), bottom - filled_to}, default_style.background);
    }
    if (underline) {
        paint_underline(painter, rect, accent_for(s));
    }
}

bool Text::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }
    return false;
}

/* Labels ****************************************************************/

Labels::Labels(
    std::initializer_list<Label> labels)
    : labels_{labels} {
}

void Labels::set_labels(std::initializer_list<Label> labels) {
    labels_ = labels;
    set_dirty();
}

void Labels::change_label(size_t index, std::string label) {
    if (index < labels_.size()) {
        labels_[index].text = label;
        set_dirty();
    }
}

void Labels::paint(Painter& painter) {
    for (auto& label : labels_) {
        painter.draw_string(
            label.pos + screen_pos(),
            style().font,
            label.color,
            style().background,
            label.text);
    }
}

void Labels::getAccessibilityText(std::string& result) {
    result = "";
    for (auto& label : labels_) {
        result += label.text;
        result += ", ";
    }
}
void Labels::getWidgetName(std::string& result) {
    result = "Labels";
}

/* LiveDateTime **********************************************************/

void LiveDateTime::on_show() {
    first_changed_ = 0;
    text.clear();
    set_dirty();
}

void LiveDateTime::on_tick_second() {
    if (!drawn() || hide_clock) return;
    rtc_time::now(datetime);
    // The seconds placeholder counts down two steps per tick (here and in format_clock()).
    if (!hide_clock && seconds_enabled && init_delay > 0) init_delay--;

    char buf[32];
    const size_t length = format_clock(buf, datetime, hide_clock, date_enabled, seconds_enabled, init_delay);
    if (std::string_view{buf, length} == std::string_view{text}) return;

    // Coalesced ticks, layout changes and theme updates need a full repaint.
    first_changed_ = 0;
    if (!dirty() && length == text.size()) {
        while (first_changed_ < length && text[first_changed_] == buf[first_changed_])
            ++first_changed_;
    }
    text.assign(buf, length);
    set_dirty();
}

LiveDateTime::LiveDateTime(
    Rect parent_rect)
    : Widget{parent_rect} {
    signal_token_tick_second = rtc_time::signal_tick_second += [this]() {
        this->on_tick_second();
    };
}

LiveDateTime::~LiveDateTime() {
    rtc_time::signal_tick_second -= signal_token_tick_second;
}

void LiveDateTime::paint(Painter& painter) {
    const auto rect = screen_rect();
    const Style& s = style();

    if (text.empty() && !hide_clock) {
        char buf[32];
        rtc_time::now(datetime);
        text.assign(buf, format_clock(buf, datetime, hide_clock, date_enabled, seconds_enabled, init_delay));
    }

    // Painter keeps the parent dirty until all children have painted. A
    // parent repaint clears our old digits, even during an ordinary tick.
    const auto start = parent() && !parent()->dirty() ? first_changed_ : 0;
    first_changed_ = 0;
    if (!start)
        painter.fill_rectangle_except(rect, printed_rect(rect.location(), s.font, text), s.background);
    painter.draw_string({rect.left() + start * s.font.char_width(), rect.top()}, s, std::string_view{text}.substr(start));
}

void LiveDateTime::set_hide_clock(bool new_value) {
    if (hide_clock == new_value) return;
    hide_clock = new_value;
    first_changed_ = 0;
    text.clear();
    set_dirty();
}

void LiveDateTime::set_date_enabled(bool new_value) {
    if (date_enabled == new_value) return;
    date_enabled = new_value;
    first_changed_ = 0;
    text.clear();
    set_dirty();
}

void LiveDateTime::set_seconds_enabled(bool new_value) {
    if (seconds_enabled == new_value) return;
    seconds_enabled = new_value;
    first_changed_ = 0;
    text.clear();
    set_dirty();
}

/* BigFrequency **********************************************************/

BigFrequency::BigFrequency(Rect parent_rect, rf::Frequency frequency)
    : Widget{parent_rect}, _frequency{frequency} {}

void BigFrequency::set(const rf::Frequency frequency) {
    if (_frequency != frequency) {
        _frequency = frequency;
        set_dirty();
    }
}

void BigFrequency::paint(Painter& painter) {
    uint32_t i, digit_def;
    std::array<char, 7> digits;
    char digit;
    Point digit_pos;
    ui::Color segment_color;

    rf::Frequency frequency{_frequency};
    const auto rect = screen_rect();  // why not use screen_rect() directly for width, ...? it may be too small, but ...

    // Erase
    painter.fill_rectangle(
        {{0, rect.location().y()}, {screen_width, 52}},
        Theme::getInstance()->bg_darkest->background);

    // Prepare digits
    if (!frequency) {
        digits.fill(10);  // ----.---
        digit_pos = {(screen_width - ((7 * digit_width) + 8)) / 2, rect.location().y()};
    } else {
        frequency /= 1000;  // GMMM.KKK(uuu)

        for (i = 0; i < 7; i++) {
            digits[6 - i] = frequency % 10;
            frequency /= 10;
        }

        // Remove leading zeros
        for (i = 0; i < 3; i++) {
            if (!digits[i])
                digits[i] = 16;  // "Don't draw" code
            else
                break;
        }

        digit_pos = {(Coord)(screen_width - ((7 * digit_width) + 8) - (i * digit_width)) / 2, rect.location().y()};
    }

    segment_color = style().foreground;

    // Draw
    for (i = 0; i < 7; i++) {
        digit = digits[i];

        if (digit < 16) {
            digit_def = segment_font[(uint8_t)digit];

            for (size_t s = 0; s < 7; s++) {
                if (digit_def & 1)
                    painter.fill_rectangle({digit_pos + segments[s].location(), segments[s].size()}, segment_color);
                digit_def >>= 1;
            }
        }

        if (i == 3) {
            // Dot
            painter.fill_rectangle({digit_pos + Point(34, 48), {4, 4}}, segment_color);
            digit_pos += {(digit_width + 8), 0};
        } else {
            digit_pos += {digit_width, 0};
        }
    }
}

/* ProgressBar ***********************************************************/

ProgressBar::ProgressBar(
    Rect parent_rect)
    : Widget{parent_rect} {
}

void ProgressBar::set_max(const uint32_t max) {
    if (max == _max) return;

    if (_value > max)
        _value = max;

    _max = max;
    set_dirty();
}

void ProgressBar::set_value(const uint32_t value) {
    const uint32_t clamped = (value > _max) ? _max : value;
    if (clamped == _value) return;

    _value = clamped;
    set_dirty();
}

void ProgressBar::getAccessibilityText(std::string& result) {
    result = to_string_dec_uint(_value) + " / " + to_string_dec_uint(_max);
}
void ProgressBar::getWidgetName(std::string& result) {
    result = "ProgressBar";
}

void ProgressBar::paint(Painter& painter) {
    const auto sr = screen_rect();
    const auto& chrome = Theme::chrome();
    // Apps colour some bars through set_style() (e.g. a beat indicator): keep that as the fill.
    const Color on = has_own_style(*this) ? style().foreground : chrome.accent;

    painter.draw_frame(sr, chrome.border);
    painter.draw_segmented_bar(
        {sr.left() + 1, sr.top() + 1, sr.width() - 2, sr.height() - 2},
        _value, _max, on, chrome.text_off, chrome.canvas, 4, 1);
}

/* ActivityDot ***********************************************************/

ActivityDot::ActivityDot(
    Rect parent_rect,
    Color color)
    : Widget{parent_rect},
      _color{color} {}

void ActivityDot::paint(Painter& painter) {
    painter.fill_rectangle(screen_rect(), _on ? _color : Theme::getInstance()->bg_medium->background);
}

void ActivityDot::toggle() {
    _on = !_on;
    set_dirty();
}

void ActivityDot::reset() {
    _on = false;
    set_dirty();
}

/* Console ***************************************************************/

Console::Console(
    Rect parent_rect)
    : Widget{parent_rect} {
}

void Console::clear(bool clear_buffer = false) {
    if (clear_buffer)
        buffer.clear();

    if (!hidden() && drawn()) {
        display.fill_rectangle(
            screen_rect(),
            Theme::chrome().canvas);
    }

    pos = {0, 0};
}

void Console::write(const std::string& message) {
    bool escape = false;

    if (!hidden() && drawn()) {
        const Style& s = style();
        const Font& font = s.font;
        auto rect = screen_rect();
        const Color background = Theme::chrome().canvas;
        const Color default_color = normal_foreground(*this);
        ui::Color pen_color = default_color;
        // Status keywords ([OK], [ERR], ...) are tinted; only within this call, no state is kept.
        ui::Color tint_color{};
        size_t tint_left = 0;

        for (size_t i = 0; i < message.length(); i++) {
            const char c = message[i];
            if (escape) {
                if (c < std::size(term_colors))
                    pen_color = term_colors[(uint8_t)c];
                else
                    pen_color = default_color;
                escape = false;
            } else {
                if (c == '\n') {
                    crlf();
                } else if (c == '\r') {
                    pos = {0, pos.y()};
                } else if (c == '\x1B') {
                    escape = true;
                } else {
                    if (c == '[' && tint_left == 0)
                        tint_left = console_keyword(message, i, tint_color);

                    auto glyph = font.glyph(c);
                    auto advance = glyph.advance();
                    // Would drawing next character be off the end? Newline.
                    if ((pos.x() + advance.x()) > rect.width())
                        crlf();

                    Point pos_glyph{
                        rect.left() + pos.x(),
                        display.scroll_area_y(pos.y())};
                    display.draw_glyph(pos_glyph, glyph, (tint_left > 0) ? tint_color : pen_color, background);
                    pos += {advance.x(), 0};
                    if (tint_left > 0) tint_left--;
                }
            }
        }
        buffer = message;
    } else {
        if (buffer.size() < 256) buffer += message;
    }
}

void Console::getAccessibilityText(std::string& result) {
    result = "{" + buffer + "}";
}
void Console::getWidgetName(std::string& result) {
    result = "Console";
}

void Console::writeln(const std::string& message) {
    write(message + "\n");
}

void Console::paint(Painter&) {
    write(buffer);
}

void Console::on_show() {
    enable_scrolling(true);
    clear();
}

bool Console::scrolling_enabled = false;

void Console::enable_scrolling(bool enable) {
    if (enable) {
        auto sr = screen_rect();
        auto line_height = style().font.line_height();

        // Count full lines that can fit in console's rectangle.
        auto max_lines = sr.height() / line_height;  // NB: int division to floor.

        // The scroll area must be a multiple of the line_height
        // or some lines will end up vertically truncated.
        scroll_height = max_lines * line_height;

        display.scroll_set_area(sr.top(), sr.top() + scroll_height);
        display.scroll_set_position(0);
        scrolling_enabled = true;
    } else {
        display.scroll_disable();
        scrolling_enabled = false;
    }
}

void Console::on_hide() {
    /* TODO: Clear region to eliminate brief flash of content at un-shifted
     * position? */
    enable_scrolling(false);
}

void Console::crlf() {
    if (hidden() || !drawn()) return;

    const auto& s = style();
    auto sr = screen_rect();
    auto line_height = s.font.line_height();

    // Advance to the next line (\n) position and "carriage return" x to 0.
    pos = {0, pos.y() + line_height};

    if (pos.y() >= scroll_height) {
        // Line is past off the "bottom", need to scroll.
        if (!scrolling_enabled)
            enable_scrolling(true);

        // See the notes in lcd_ili9341.hpp about how scrolling works.
        // The gist is that VSA will be moved to scroll the "top" off the
        // screen. The drawing code uses 'scroll_area_y' to get the actual
        // screen coordinate based on VSA. The "bottom" line is *always*
        // at 'VSA + ((max_lines - 1) * line_height)' and so is constant.
        pos = {0, scroll_height - line_height};

        // Scroll off the "top" line.
        display.scroll(-line_height);

        // Clear the new line at the "bottom" (same colour as clear() and write()).
        Rect dirty{sr.left(), display.scroll_area_y(pos.y()), sr.width(), line_height};
        display.fill_rectangle(dirty, Theme::chrome().canvas);
    }
}

/* Checkbox **************************************************************/

Checkbox::Checkbox(
    Point parent_pos,
    size_t length,
    std::string text,
    bool small)
    : Widget{},
      text_{text},
      small_{small} {
    if (!small_)
        set_parent_rect({parent_pos, {static_cast<ui::Dim>((8 * length) + 24), 24}});
    else
        set_parent_rect({parent_pos, {static_cast<ui::Dim>((8 * length) + 16), 16}});

    set_focusable(true);
}

void Checkbox::set_text(const std::string& value) {
    text_ = value;
    set_dirty();
}

bool Checkbox::set_value(const bool value) {
    value_ = value;
    set_dirty();

    if (on_select) {
        on_select(*this, value_);
        return true;
    }

    return false;
}

void Checkbox::getAccessibilityText(std::string& result) {
    result = text_ + ((value_) ? " checked" : " unchecked");
}
void Checkbox::getWidgetName(std::string& result) {
    result = "Checkbox";
}

bool Checkbox::value() const {
    return value_;
}

void Checkbox::paint(Painter& painter) {
    const auto r = screen_rect();
    const Style& s = style();
    const auto& chrome = Theme::chrome();
    const bool focused = has_focus() || highlighted();

    const int x = r.left();
    const int y = r.top();
    const int box = small_ ? 16 : 24;
    const int label_gap = small_ ? 2 : 4;
    const Rect inside{x + 1, y + 1, box - 2, box - 2};

    painter.draw_frame({x, y, box, box}, focused ? chrome.accent : chrome.border);
    if (value_) {
        painter.draw_frame(inside, s.background);
        const bool amber = Theme::id() == Theme::NextorixAmber;
        painter.fill_rectangle({x + 2, y + 2, box - 4, box - 4}, amber ? chrome.accent : chrome.ok);
        if (amber) {
            const int mid = box / 2;
            // A tick remains legible without relying on color alone.
            for (int i = -4; i <= 4; ++i)
                painter.draw_vline({x + mid + i, y + mid + 2 - std::abs(i + 1)}, 2, chrome.canvas);
        }
    } else {
        painter.fill_rectangle(inside, s.background);
    }

    const Size label_size = fixed_text_size(s.font, text_.length());
    const Style label_style{.font = s.font, .background = s.background, .foreground = focused ? chrome.accent_bright : s.foreground};
    painter.draw_string(
        {x + box + label_gap, y + (box - label_size.height()) / 2},
        label_style,
        text_);
}

bool Checkbox::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        set_value(not value_);
        return true;
    }

    return false;
}

bool Checkbox::on_keyboard(const KeyboardEvent event) {
    if (event == 10 || event == 32) {
        set_value(not value_);
        return true;
    }
    return false;
}

bool Checkbox::on_touch(const TouchEvent event) {
    switch (event.type) {
        case TouchEvent::Type::Start:
            set_highlighted(true);
            set_dirty();
            return true;

        case TouchEvent::Type::End:
            set_highlighted(false);
            value_ = not value_;
            set_dirty();
            if (on_select) {
                on_select(*this, value_);
            }
            return true;

        default:
            return false;
    }
}

/* Button ****************************************************************/

Button::Button(
    Rect parent_rect,
    std::string text,
    bool instant_exec)
    : Widget{parent_rect},
      text_{text},
      instant_exec_{instant_exec} {
    set_focusable(true);
}

void Button::set_text(const std::string& value) {
    text_ = value;
    set_dirty();
}

std::string Button::text() const {
    return text_;
}

void Button::getAccessibilityText(std::string& result) {
    result = text_;
}
void Button::getWidgetName(std::string& result) {
    result = "Button";
}

void Button::paint(Painter& painter) {
    paint_text_button(painter, *this, text_);
}

void Button::on_focus() {
    if (on_highlight)
        on_highlight(*this);
}

bool Button::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    } else {
        if (on_dir) {
            return on_dir(*this, key);
        }
    }

    return false;
}

bool Button::on_keyboard(const KeyboardEvent event) {
    if (event == 10 || event == 32) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }
    return false;
}

bool Button::on_touch(const TouchEvent event) {
    switch (event.type) {
        case TouchEvent::Type::Start:
            set_highlighted(true);
            set_dirty();
            if (on_touch_press) {
                on_touch_press(*this);
            }
            if (on_select && instant_exec_) {
                on_select(*this);
            }
            return true;

        case TouchEvent::Type::End:
            set_highlighted(false);
            set_dirty();
            if (on_touch_release) {
                on_touch_release(*this);
            }
            if (on_select && !instant_exec_) {
                on_select(*this);
            }
            return true;

        default:
            return false;
    }
#if 0
	switch(event.type) {
	case TouchEvent::Type::Start:
		flags.highlighted = true;
		set_dirty();
		return true;

	case TouchEvent::Type::Move:
		{
			const bool new_highlighted = screen_rect().contains(event.point);
			if( flags.highlighted != new_highlighted ) {
				flags.highlighted = new_highlighted;
				set_dirty();
			}
		}
		return true;

	case TouchEvent::Type::End:
		if( flags.highlighted ) {
			flags.highlighted = false;
			set_dirty();
			if( on_select ) {
				on_select(*this);
			}
		}
		return true;

	default:
		return false;
	}
#endif
}

/* ButtonWithEncoder ****************************************************************/

ButtonWithEncoder::ButtonWithEncoder(
    Rect parent_rect,
    std::string text,
    bool instant_exec)
    : Widget{parent_rect},
      text_{text},
      instant_exec_{instant_exec} {
    set_focusable(true);
}

void ButtonWithEncoder::set_text(const std::string& value) {
    text_ = value;
    set_dirty();
}
int32_t ButtonWithEncoder::get_encoder_delta() {
    return encoder_delta;
}
void ButtonWithEncoder::set_encoder_delta(const int32_t delta) {
    encoder_delta = delta;
}

std::string ButtonWithEncoder::text() const {
    return text_;
}

void ButtonWithEncoder::getAccessibilityText(std::string& result) {
    result = text_;
}
void ButtonWithEncoder::getWidgetName(std::string& result) {
    result = "ButtonWithEncoder";
}

void ButtonWithEncoder::paint(Painter& painter) {
    paint_text_button(painter, *this, text_);
}

void ButtonWithEncoder::on_focus() {
    if (on_highlight)
        on_highlight(*this);
}

bool ButtonWithEncoder::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    } else {
        if (on_dir) {
            return on_dir(*this, key);
        }
    }

    return false;
}

bool ButtonWithEncoder::on_keyboard(const KeyboardEvent key) {
    if (key == 32 || key == 10) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }
    return false;
}

bool ButtonWithEncoder::on_touch(const TouchEvent event) {
    switch (event.type) {
        case TouchEvent::Type::Start:
            set_highlighted(true);
            set_dirty();
            if (on_touch_press) {
                on_touch_press(*this);
            }
            if (on_select && instant_exec_) {
                on_select(*this);
            }
            return true;

        case TouchEvent::Type::End:
            set_highlighted(false);
            set_dirty();
            if (on_touch_release) {
                on_touch_release(*this);
            }
            if (on_select && !instant_exec_) {
                on_select(*this);
            }
            return true;

        default:
            return false;
    }
#if 0
	switch(event.type) {
	case TouchEvent::Type::Start:
		flags.highlighted = true;
		set_dirty();
		return true;

	case TouchEvent::Type::Move:
		{
			const bool new_highlighted = screen_rect().contains(event.point);
			if( flags.highlighted != new_highlighted ) {
				flags.highlighted = new_highlighted;
				set_dirty();
			}
		}
		return true;

	case TouchEvent::Type::End:
		if( flags.highlighted ) {
			flags.highlighted = false;
			set_dirty();
			if( on_select ) {
				on_select(*this);
			}
		}
		return true;

	default:
		return false;
	}
#endif
}
bool ButtonWithEncoder::on_encoder(const EncoderEvent delta) {
    if (delta != 0) {
        encoder_delta += delta;
        delta_change = true;
        if (on_change) on_change();
    } else
        delta_change = 0;
    return true;
}

/* NewButton ****************************************************************/

NewButton::NewButton(
    Rect parent_rect,
    std::string text,
    const Bitmap* bitmap)
    : NewButton{parent_rect,
                text,
                bitmap,
                (Theme::id() == Theme::NextorixAmber)
                    ? Theme::chrome().text
                    : Theme::getInstance()->fg_darkcyan->foreground} {}

NewButton::NewButton(
    Rect parent_rect,
    std::string text,
    const Bitmap* bitmap,
    Color color,
    bool vertical_center)
    : Widget{parent_rect},
      color_{color},
      text_{text},
      bitmap_{bitmap},
      vertical_center_{vertical_center} {
    set_focusable(true);
}

void NewButton::set_text(const std::string& value) {
    text_ = value;
    set_dirty();
}

void NewButton::getAccessibilityText(std::string& result) {
    result = text_;
}
void NewButton::getWidgetName(std::string& result) {
    result = "NewButton";
}

std::string NewButton::text() const {
    return text_;
}

void NewButton::set_bitmap(const Bitmap* bitmap) {
    bitmap_ = bitmap;
    set_dirty();
}

const Bitmap* NewButton::bitmap() {
    return bitmap_;
}

void NewButton::set_color(Color color) {
    color_ = color;
    set_dirty();
}

void NewButton::set_bg_color(Color color) {
    bg_color_ = color;
    set_dirty();
}

void NewButton::set_vertical_center(bool value) {
    vertical_center_ = value;
    set_dirty();
}

ui::Color NewButton::color() {
    return color_;
}

void NewButton::paint(Painter& painter) {
    if (!bitmap_ && text_.empty())
        return;

    const auto r = screen_rect();
    const Style btn_style = paint_style();
    const Font& font = btn_style.font;
    const auto& chrome = Theme::chrome();
    const bool pressed = highlighted();
    const bool focused = !pressed && has_focus();
    const Color accent = accent_for(style());

    // At rest a label or icon that would match the fill falls back to the text colour.
    const Color fill = btn_style.background;
    Color label_color = btn_style.foreground;
    if (!pressed && !focused && (label_color.v == fill.v)) label_color = chrome.text;

    // Icon colours carry state (shift key, app identity): when focused only a neutral icon, or one
    // that would vanish on the fill, takes the label colour of paint_style(); pressed always does.
    const bool neutral_icon = (color_.v == chrome.text.v) || (color_.v == Theme::getInstance()->fg_light->foreground.v);
    Color icon_color = color_;
    if (pressed || (focused && (neutral_icon || color_.v == fill.v))) {
        icon_color = btn_style.foreground;
    } else if (!focused && (color_.v == fill.v)) {
        icon_color = label_color;
    }

    // Truncated to the width without copying (fixed-width font).
    std::string_view label{text_};
    if (static_cast<int>(label.length()) * font.char_width() > r.width() - 2) {
        label = label.substr(0, static_cast<size_t>((r.width() - 2) / font.char_width()));
    }
    const Size label_size = fixed_text_size(font, label.length());

    Point bmp_pos{};
    Point label_pos{};
    int y = r.top();
    if (vertical_center_) {
        const int bmp_h = bitmap_ ? bitmap_->size.height() : 0;
        const int txt_h = !text_.empty() ? font.line_height() : 0;
        int spacing = 0;
        if (bmp_h > 0 && txt_h > 0) {
            const int content_height = bmp_h + txt_h;
            const int remaining_space = r.height() - content_height;
            spacing = std::max(4, remaining_space / 3);
        }
        const int total_height = bmp_h + txt_h + spacing;
        y += (r.height() - total_height) / 2;

        if (bitmap_) {
            bmp_pos = {r.left() + (r.width() / 2) - (bitmap_->size.width() / 2), y};
            y += bitmap_->size.height();
            y += spacing;
        }
        label_pos = {r.left() + (r.width() - label_size.width()) / 2, y};
    } else {  // no valign
        if (bitmap_) {
            bmp_pos = {r.left() + (r.width() / 2) - (bitmap_->size.width() / 2), r.top() + 6};
            y += bitmap_->size.height() - 6;
        }
        label_pos = {r.left() + (r.width() - label_size.width()) / 2, y + (r.height() - label_size.height()) / 2};
    }

    const Rect icon_cell = bitmap_ ? Rect{bmp_pos, bitmap_->size} : Rect{};
    const Rect label_cell = printed_rect(label_pos, font, label);

    const bool frame = !pressed && (r.height() >= 12) && frame_clears(r, icon_cell, false) && frame_clears(r, label_cell, true);
    const Rect body = focus_body(painter, r, frame, focused, accent, icon_cell, label_cell);

    if (!icon_cell.is_empty() && !label_cell.is_empty() && (icon_cell.bottom() <= label_cell.top())) {
        // Icon above label: split the body between them so no pixel is filled and then drawn over.
        const int split = std::min(std::max(icon_cell.bottom(), body.top()), body.bottom());
        painter.fill_rectangle_except({body.left(), body.top(), body.width(), split - body.top()}, icon_cell, fill);
        painter.fill_rectangle_except({body.left(), split, body.width(), body.bottom() - split}, label_cell, fill);
    } else if (label_cell.is_empty()) {
        painter.fill_rectangle_except(body, icon_cell, fill);
    } else {
        painter.fill_rectangle_except(body, label_cell, fill);
    }

    if (bitmap_) {
        painter.draw_bitmap(
            bmp_pos,
            *bitmap_,
            icon_color,
            fill);
    }

    if (!label.empty()) {
        painter.draw_string(label_pos, font, label_color, fill, label);
    }

    if (frame) painter.draw_frame(r, frame_color(focused, accent, label_color));
}

Style NewButton::paint_style() {
    MutableStyle s{style()};
    const auto& chrome = Theme::chrome();

    if (highlighted()) {
        s.background = accent_for(style());
        s.foreground = Color::black();
    } else if (has_focus()) {
        s.background = chrome.elevated;
        s.foreground = chrome.accent_bright;
    } else {
        // The theme's default background means no caller-chosen colour: surface fill, like Button.
        s.background = (bg_color_.v == Theme::getInstance()->bg_medium->background.v) ? chrome.surface : bg_color_;
        s.foreground = normal_foreground(*this);
    }

    return s;
}

void NewButton::on_focus() {
    if (on_highlight)
        on_highlight(*this);
}

bool NewButton::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            on_select();
            return true;
        }
    } else {
        if (on_dir) {
            return on_dir(*this, key);
        }
    }

    return false;
}

bool NewButton::on_keyboard(const KeyboardEvent key) {
    if (key == 32 || key == 10) {
        if (on_select) {
            on_select();
            return true;
        }
    }
    return false;
}

bool NewButton::on_touch(const TouchEvent event) {
    switch (event.type) {
        case TouchEvent::Type::Start:
            set_highlighted(true);
            set_dirty();
            return true;

        case TouchEvent::Type::End:
            set_highlighted(false);
            set_dirty();
            if (on_select) {
                on_select();
            }
            return true;

        default:
            return false;
    }
}

/* Image *****************************************************************/

Image::Image()
    : Image{{}, nullptr, Theme::getInstance()->bg_darkest->foreground, Theme::getInstance()->bg_darkest->background} {
}

Image::Image(
    const Rect parent_rect,
    const Bitmap* bitmap,
    const Color foreground,
    const Color background)
    : Widget{parent_rect},
      bitmap_{bitmap},
      foreground_{foreground},
      background_{background} {
}

void Image::set_bitmap(const Bitmap* bitmap) {
    bitmap_ = bitmap;
    set_dirty();
}

void Image::set_foreground(const Color color) {
    if (foreground_.v == color.v) return;
    foreground_ = color;
    set_dirty();
}

void Image::set_background(const Color color) {
    if (background_.v == color.v) return;
    background_ = color;
    set_dirty();
}

void Image::invert_colors() {
    Color temp;

    temp = background_;
    background_ = foreground_;
    foreground_ = temp;
    set_dirty();
}

void Image::paint(Painter& painter) {
    if (bitmap_) {
        // Code also handles ImageButton behavior.
        const auto& chrome = Theme::chrome();
        // A magenta background is the bitmap transparency key: keep it transparent in every state.
        const bool transparent = (background_.v == Color::magenta().v);
        Color fg = foreground_;
        Color bg = background_;
        if (highlighted()) {
            fg = transparent ? chrome.accent : Color::black();
            if (!transparent) bg = chrome.accent;
        } else if (has_focus()) {
            if (transparent) {
                fg = chrome.accent_bright;
            } else {
                // Inverse block in the icon's own colour, so state colours stay visible while focused.
                bg = (foreground_.v == chrome.canvas.v) ? chrome.accent : foreground_;
                fg = chrome.canvas;
            }
        }
        painter.draw_bitmap(
            screen_pos(),
            *bitmap_,
            fg,
            bg);
    }
}

/* ImageButton ***********************************************************/

// TODO: Virtually all this code is duplicated from Button. Base class?

ImageButton::ImageButton(
    const Rect parent_rect,
    const Bitmap* bitmap,
    const Color foreground,
    const Color background)
    : Image{parent_rect, bitmap, foreground, background} {
    set_focusable(true);
}

void ImageButton::getAccessibilityText(std::string& result) {
    result = "image";
}
void ImageButton::getWidgetName(std::string& result) {
    result = "ImageButton";
}

bool ImageButton::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }

    return false;
}

bool ImageButton::on_keyboard(const KeyboardEvent key) {
    if (key == 32 || key == 10) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }
    return false;
}

bool ImageButton::on_touch(const TouchEvent event) {
    switch (event.type) {
        case TouchEvent::Type::Start:
            set_highlighted(true);
            set_dirty();
            return true;

        case TouchEvent::Type::End:
            set_highlighted(false);
            set_dirty();
            if (on_select) {
                on_select(*this);
            }
            return true;

        default:
            return false;
    }
}

/* ImageToggle ***********************************************************/
ImageToggle::ImageToggle(
    Rect parent_rect,
    const Bitmap* bitmap_)
    : ImageToggle{parent_rect,
                  bitmap_,
                  Theme::getInstance()->fg_green->foreground,
                  Theme::getInstance()->fg_light->foreground,
                  Theme::getInstance()->bg_dark->background} {}

ImageToggle::ImageToggle(
    Rect parent_rect,
    const Bitmap* bitmap_,
    Color foreground_true,
    Color foreground_false,
    Color background_)
    : ImageToggle{parent_rect,
                  bitmap_,
                  bitmap_,
                  foreground_true,
                  background_,
                  foreground_false,
                  background_} {}

ImageToggle::ImageToggle(
    Rect parent_rect,
    const Bitmap* bitmap_true,
    const Bitmap* bitmap_false,
    Color foreground_true,
    Color background_true,
    Color foreground_false,
    Color background_false)
    : ImageButton{parent_rect, bitmap_false, foreground_false, background_false},
      bitmap_true_{bitmap_true},
      bitmap_false_{bitmap_false},
      foreground_true_{foreground_true},
      background_true_{background_true},
      foreground_false_{foreground_false},
      background_false_{background_false},
      value_{false} {
    ImageButton::on_select = [this](ImageButton&) {
        set_value(!value());
    };
}

bool ImageToggle::value() const {
    return value_;
}

void ImageToggle::getAccessibilityText(std::string& result) {
    result = value_ ? "checked" : "unchecked";
}
void ImageToggle::getWidgetName(std::string& result) {
    result = "ImageToggle";
}

void ImageToggle::set_value(bool b) {
    if (b == value_)
        return;

    value_ = b;
    set_bitmap(b ? bitmap_true_ : bitmap_false_);
    set_foreground(b ? foreground_true_ : foreground_false_);
    set_background(b ? background_true_ : background_false_);

    if (on_change)
        on_change(b);
}

/* ImageOptionsField *****************************************************/

ImageOptionsField::ImageOptionsField(
    Rect parent_rect,
    Color foreground,
    Color background,
    options_t options)
    : Widget{parent_rect},
      options{std::move(options)},
      foreground_{foreground},
      background_{background} {
    set_focusable(true);
}

size_t ImageOptionsField::selected_index() const {
    return selected_index_;
}

size_t ImageOptionsField::selected_index_value() const {
    return selected_index_ < options.size() ? options[selected_index_].second : 0;
}

void ImageOptionsField::getAccessibilityText(std::string& result) {
    result = "selected index: " + to_string_dec_uint(selected_index_);
}
void ImageOptionsField::getWidgetName(std::string& result) {
    result = "ImageOptionsField";
}

void ImageOptionsField::set_selected_index(const size_t new_index) {
    if (new_index < options.size()) {
        if (new_index != selected_index()) {
            selected_index_ = new_index;
            if (on_change) {
                on_change(selected_index(), options[selected_index()].second);
            }
            set_dirty();
        }
    }
}

void ImageOptionsField::set_by_value(value_t v) {
    size_t new_index = 0;
    for (const auto& option : options) {
        if (option.second == v) {
            set_selected_index(new_index);
            return;
        }

        new_index++;
    }

    // No exact match was found, default to 0.
    set_selected_index(0);
}

void ImageOptionsField::set_options(options_t new_options) {
    options = std::move(new_options);

    // Set an invalid index to force on_change.
    selected_index_ = (size_t)-1;
    set_selected_index(0);
    set_dirty();
}

void ImageOptionsField::paint(Painter& painter) {
    const bool selected = (has_focus() || highlighted());
    const auto& chrome = Theme::chrome();

    // The frame surrounds the bitmap drawn at +2,+2, so it extends 4px past the rect; callers size
    // the rect to the bitmap, so it cannot move inside without moving the image.
    painter.draw_frame(
        {screen_rect().location(), {screen_rect().size().width() + 4, screen_rect().size().height() + 4}},
        selected ? chrome.accent : chrome.border);

    if (selected_index_ < options.size() && options[selected_index_].first) {
        painter.draw_bitmap(
            {screen_pos().x() + 2, screen_pos().y() + 2},
            *options[selected_index_].first,
            foreground_,
            background_);
    } else {
        const auto r = screen_rect();
        painter.fill_rectangle({r.left() + 1, r.top() + 1, r.width() + 2, r.height() + 2}, background_);
    }
}

void ImageOptionsField::on_focus() {
    if (on_show_options) {
        on_show_options();
    }
}

bool ImageOptionsField::on_encoder(const EncoderEvent delta) {
    if (options.empty()) return false;
    const auto index = clip<int64_t>(static_cast<int64_t>(selected_index()) + delta, 0, options.size() - 1);
    set_selected_index(index);
    return true;
}

bool ImageOptionsField::on_keyboard(const KeyboardEvent key) {
    if (key == '+' || key == ' ' || key == 10) return on_encoder(1);
    if (key == '-' || key == 8) return on_encoder(-1);
    return false;
}

bool ImageOptionsField::on_key(const KeyEvent event) {
    if (event == KeyEvent::Select) {
        on_encoder(1);
        return true;
    }
    return false;
}

bool ImageOptionsField::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
    }
    return true;
}

/* OptionsField **********************************************************/

OptionsField::OptionsField(
    Point parent_pos,
    size_t length,
    options_t options,
    bool centered)
    : Widget{{parent_pos, {8 * (int)length, 16}}},
      length_{length},
      options_{std::move(options)},
      centered_{centered} {
    set_focusable(true);
}

size_t OptionsField::selected_index() const {
    return selected_index_;
}

const OptionsField::name_t& OptionsField::selected_index_name() const {
    static const name_t empty{};
    return selected_index_ < options_.size() ? options_[selected_index_].first : empty;
}

const OptionsField::value_t& OptionsField::selected_index_value() const {
    static constexpr value_t empty = 0;
    return selected_index_ < options_.size() ? options_[selected_index_].second : empty;
}

void OptionsField::getAccessibilityText(std::string& result) {
    result = "options: ";
    bool first = true;
    for (const auto& option : options_) {
        if (!first) result += " ,";
        first = false;
        result += option.first;
    }
    result += "; selected: " + selected_index_name();
}
void OptionsField::getWidgetName(std::string& result) {
    result = "OptionsField";
}

void OptionsField::set_selected_index(const size_t new_index, bool trigger_change) {
    if (new_index < options_.size()) {
        if (new_index != selected_index() || trigger_change) {
            selected_index_ = new_index;
            if (on_change) {
                on_change(selected_index(), options_[selected_index()].second);
            }
            set_dirty();
        }
    }
}

void OptionsField::set_by_value(value_t v) {
    size_t new_index = 0;
    for (const auto& option : options_) {
        if (option.second == v) {
            set_selected_index(new_index);
            return;
        }
        new_index++;
    }

    // No exact match was found, default to 0.
    set_selected_index(0);
}

void OptionsField::set_by_nearest_value(value_t v) {
    size_t new_index = 0;
    size_t curr_index = 0;
    int64_t min_diff = INT64_MAX;

    for (const auto& option : options_) {
        const int64_t diff = std::abs(static_cast<int64_t>(v) - option.second);
        if (diff < min_diff) {
            min_diff = diff;
            new_index = curr_index;
        }

        curr_index++;
    }

    set_selected_index(new_index);
}

void OptionsField::set_options(options_t new_options) {
    options_ = std::move(new_options);

    // Set an invalid index to force on_change.
    selected_index_ = (size_t)-1;
    set_selected_index(0);
    set_dirty();
}

void OptionsField::paint(Painter& painter) {
    const Style& s = style();
    const bool focused = has_focus();
    const Style paint_style = focused ? focused_field_style(s.font) : s;
    const Rect area{screen_rect().location(), {(int)length_ * 8, 16}};

    std::string_view temp{};
    Point draw_pos = area.location();
    if (selected_index() < options_.size()) {
        temp = selected_index_name();
        if (temp.length() > length_)
            temp = temp.substr(0, length_);

        if (centered_) {
            // 8 is because big font width is 8px
            // type is from: struct Point : constexpr int x() const
            int text_width = temp.length() * 8;
            int available_width = length_ * 8;
            int x_offset = (available_width - text_width) / 2;
            draw_pos = {draw_pos.x() + x_offset, draw_pos.y()};
        }
    }

    // Covers the field cell except the focused underline row: value text first, the rest in canvas.
    const Rect fill_area{area.left(), area.top(), area.width(), area.height() - (focused ? 1 : 0)};
    painter.fill_rectangle_except(fill_area, printed_rect(draw_pos, paint_style.font, temp), Theme::chrome().canvas);

    if (!temp.empty()) {
        painter.draw_string(
            draw_pos,
            paint_style,
            temp);
    }

    if (focused) {
        paint_underline(painter, area, accent_for(s));
    }
}

void OptionsField::on_focus() {
    if (on_show_options) {
        on_show_options();
    }
}

// Most knob events move one step. Only a full turn through the list needs division.
static size_t wrapped_index(size_t index, size_t count, EncoderEvent delta) {
    if (index >= count) index = 0;
    size_t steps = delta < 0 ? 0u - static_cast<uint32_t>(delta) : static_cast<uint32_t>(delta);
    if (steps >= count) steps %= count;
    if (delta < 0)
        return steps > index ? count - (steps - index) : index - steps;
    return steps >= count - index ? steps - (count - index) : index + steps;
}

bool OptionsField::on_encoder(const EncoderEvent delta) {
    if (options_.empty()) return false;
    set_selected_index(wrapped_index(selected_index(), options_.size(), delta));
    return true;
}
bool OptionsField::on_keyboard(const KeyboardEvent key) {
    if (key == '+' || key == ' ' || key == 10) return on_encoder(1);
    if (key == '-' || key == 8) return on_encoder(-1);
    return false;
}

bool OptionsField::on_key(const KeyEvent event) {
    if (event == KeyEvent::Select) {
        on_encoder(1);
        return true;
    }
    return false;
}

bool OptionsField::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
    }
    return true;
}

/* TextEdit ***********************************************************/

TextEdit::TextEdit(
    std::string& str,
    size_t max_length,
    Point position,
    uint32_t length)
    : Widget{{position, {8 * static_cast<int>(length), 16}}},
      text_{str},
      max_length_{std::max<size_t>(max_length, str.length())},
      char_count_{std::max<uint32_t>(length, 1)},
      cursor_pos_{text_.length()},
      insert_mode_{true} {
    set_focusable(true);
}

const std::string& TextEdit::value() const {
    return text_;
}

void TextEdit::getAccessibilityText(std::string& result) {
    result = text_;
}
void TextEdit::getWidgetName(std::string& result) {
    result = "TextEdit";
}

void TextEdit::set_cursor(uint32_t pos) {
    cursor_pos_ = std::min<size_t>(pos, text_.length());
    set_dirty();
}

void TextEdit::set_insert_mode() {
    insert_mode_ = true;
}

void TextEdit::set_overwrite_mode() {
    insert_mode_ = false;
}

void TextEdit::char_add(char c) {
    // Don't add if inserting and at max_length and
    // don't overwrite if past the end of the text.
    if ((text_.length() >= max_length_ && insert_mode_) ||
        (cursor_pos_ >= text_.length() && !insert_mode_))
        return;

    if (insert_mode_)
        text_.insert(cursor_pos_, 1, c);
    else
        text_[cursor_pos_] = c;

    cursor_pos_++;
    set_dirty();
}

void TextEdit::char_delete() {
    if (cursor_pos_ == 0)
        return;

    cursor_pos_--;
    text_.erase(cursor_pos_, 1);
    set_dirty();
}

void TextEdit::paint(Painter& painter) {
    auto rect = screen_rect();
    const Style& s = style();
    const bool focused = has_focus();
    const Style text_style = focused ? focused_field_style(s.font) : s;
    auto offset = 0;

    // Does the string need to be shifted?
    if (cursor_pos_ >= char_count_)
        offset = cursor_pos_ - char_count_ + 1;

    // Draw the text starting at the offset.
    for (uint32_t i = 0; i < char_count_; i++) {
        // Using draw_char to blank the rest of the line with spaces produces less flicker.
        auto c = (i + offset < text_.length()) ? text_[i + offset] : ' ';

        painter.draw_char(
            {rect.location().x() + (static_cast<int>(i) * char_width), rect.location().y()},
            text_style, c);
    }

    // Determine cursor position on screen (either the cursor position or the last char).
    int32_t cursor_x = char_width * (offset > 0 ? char_count_ - 1 : cursor_pos_);
    Point cursor_point{screen_pos().x() + cursor_x, screen_pos().y()};
    // While focused the cursor is the active edit position: inverse block in the accent colour.
    const Style cursor_style = focused ? Style{.font = s.font, .background = Theme::chrome().accent, .foreground = Color::black()} : text_style.invert();

    // Invert the cursor character when in overwrite mode.
    if (!insert_mode_ && (cursor_pos_) < text_.length())
        painter.draw_char(cursor_point, cursor_style, text_[cursor_pos_]);

    // Draw the cursor.
    Rect cursor_box{cursor_point, {char_width, char_height}};
    painter.draw_rectangle(cursor_box, cursor_style.background);
}

bool TextEdit::on_key(const KeyEvent key) {
    if (key == KeyEvent::Left && cursor_pos_ > 0)
        cursor_pos_--;
    else if (key == KeyEvent::Right && cursor_pos_ < text_.length())
        cursor_pos_++;
    else if (key == KeyEvent::Select) {
        if (key_is_long_pressed(key)) {
            // Delete text to the cursor.
            text_ = text_.substr(cursor_pos_);
            set_cursor(0);
        } else {
            insert_mode_ = !insert_mode_;
        }
    } else
        return false;

    set_dirty();
    return true;
}

bool TextEdit::on_keyboard(const KeyboardEvent key) {
    // if ascii printable
    if (key >= 0x20 && key <= 0x7e) {
        char_add(key);
        return true;
    }
    if (key == 8) {
        char_delete();
        return true;
    }
    return false;
}

bool TextEdit::on_encoder(const EncoderEvent delta) {
    // Include the insertion position after the last character when wrapping.
    set_cursor(wrapped_index(cursor_pos_, text_.length() + 1, delta));
    return true;
}

bool TextEdit::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start)
        focus();

    set_dirty();
    return true;
}

void TextEdit::on_focus() {
    // Enable long press on "Select".
    SwitchesState config;
    config[toUType(Switch::Sel)] = true;
    set_switches_long_press_config(config);
}

void TextEdit::on_blur() {
    // Reset long press.
    SwitchesState config{};
    set_switches_long_press_config(config);
}

/* TextField *************************************************************/

TextField::TextField(Rect parent_rect, std::string text)
    : Text(parent_rect, std::move(text)) {
    set_focusable(true);
}

const std::string& TextField::get_text() const {
    return text;
}

void TextField::getAccessibilityText(std::string& result) {
    result = text;
}
void TextField::getWidgetName(std::string& result) {
    result = "TextField";
}

void TextField::set_text(std::string_view value) {
    set(value);
    if (on_change)
        on_change(*this);
}

bool TextField::on_key(KeyEvent key) {
    if (key == KeyEvent::Select && on_select) {
        on_select(*this);
        return true;
    }

    return false;
}

bool TextField::on_encoder(EncoderEvent delta) {
    if (on_encoder_change) {
        on_encoder_change(*this, delta);
        return true;
    }

    return false;
}

bool TextField::on_touch(TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
        return true;
    }

    return false;
}

/* BatteryIcon *************************************************************/

BatteryIcon::BatteryIcon(Rect parent_rect, uint8_t percent)
    : Widget(parent_rect) {
    this->set_battery(percent <= 100 ? 1 : 0, percent, false, false);
    set_focusable(true);
}

void BatteryIcon::getAccessibilityText(std::string& result) {
    result = to_string_dec_uint(percent_) + "%";
}
void BatteryIcon::getWidgetName(std::string& result) {
    result = "Battery percent";
}

void BatteryIcon::set_battery(uint8_t valid_mask, uint8_t percentage, bool charge, bool batt_changed) {
    if (!(valid_mask & battery::BatteryManagement::BATT_VALID_VOLTAGE)) percentage = 102;
    if (charge == charge_ && percent_ == percentage && valid_ == valid_mask && batt_changed == batt_changed_) return;
    percent_ = percentage;
    charge_ = charge;
    valid_ = valid_mask;
    batt_changed_ = batt_changed;

    set_dirty();
}

bool BatteryIcon::on_key(KeyEvent key) {
    if (key == KeyEvent::Select && on_select) {
        on_select();
        return true;
    }
    return false;
}

bool BatteryIcon::on_touch(TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
        return true;
    }
    if (event.type == TouchEvent::Type::End && on_select) {
        on_select();
        return true;
    }
    return false;
}
void BatteryIcon::paint(Painter& painter) {
    const ui::Rect rect = screen_rect();
    const auto& chrome = Theme::chrome();
    const bool focused = has_focus() || highlighted();
    // Title-bar fill.
    const Color bg = focused ? chrome.elevated : chrome.surface;
    ui::Color battColor = charge_ ? chrome.ok : (focused ? chrome.accent_bright : chrome.text);
    if (batt_changed_) battColor = chrome.accent;
    // The Settings preview and live meter share one 16x16 outline.
    painter.draw_bitmap(rect.location(), bitmap_icon_batt_icon, battColor, bg);
    if (percent_ > 100) {  // error / unk
        painter.draw_string({rect.left() + 6, rect.top() + 4}, font::fixed_5x8, focused ? chrome.accent_bright : chrome.text, bg, "?");
        return;
    }
    constexpr int ppx = 9;
    const int ptd = (percent_ * ppx * 2 + 100) / 200;        // pixels to draw, rounded half up

    if (!charge_) {
        if (percent_ >= 70)
            battColor = chrome.text;
        else if (percent_ >= 40)
            battColor = chrome.accent;
        else
            battColor = chrome.alert;
    }
    if (batt_changed_) battColor = chrome.accent;
    // fill the bars, bottom up
    if (ptd > 0) {
        painter.fill_rectangle({rect.left() + 5, rect.top() + 13 - ptd, 6, ptd}, battColor);
    }
}

/* BatteryTextField *************************************************************/

BatteryTextField::BatteryTextField(Rect parent_rect, uint8_t percent)
    : Widget(parent_rect) {
    this->set_battery(percent <= 100 ? 1 : 0, percent, false, false);
    set_focusable(true);
}

void BatteryTextField::paint(Painter& painter) {
    const auto& chrome = Theme::chrome();
    const bool focused = has_focus() || highlighted();
    const Color bg = focused ? chrome.elevated : chrome.surface;
    const Color fg = batt_changed_ ? chrome.accent : charge_      ? chrome.ok
                                                 : percent_ <= 15 ? chrome.alert
                                                 : focused        ? chrome.accent_bright
                                                                  : chrome.text;
    const auto rect = screen_rect();
    char digits[5];
    char* end = digits;
    if (batt_changed_ || charge_) *end++ = batt_changed_ ? '!' : '+';
    if (percent_ <= 100) {
        end = put_dec(end, percent_, 1);
        *end++ = '%';
    } else {
        *end++ = '-';
        *end++ = '-';
    }
    const std::string_view value{digits, static_cast<size_t>(end - digits)};
    const auto& face = font::fixed_5x8;
    const Point pos{rect.center().x() - static_cast<int>(value.size()) * face.char_width() / 2, rect.top() + 4};
    painter.fill_rectangle_except(rect, printed_rect(pos, face, value), bg);
    painter.draw_string(pos, face, fg, bg, value);
}

void BatteryTextField::getAccessibilityText(std::string& result) {
    result = to_string_dec_uint(percent_) + "%";
}
void BatteryTextField::getWidgetName(std::string& result) {
    result = "Battery percent";
}

void BatteryTextField::set_battery(uint8_t valid_mask, uint8_t percentage, bool charge, bool batt_changed) {
    if (!(valid_mask & battery::BatteryManagement::BATT_VALID_VOLTAGE)) percentage = 102;
    if (charge == charge_ && percent_ == percentage && valid_ == valid_mask && batt_changed == batt_changed_) return;
    charge_ = charge;
    percent_ = percentage;
    valid_ = valid_mask;
    batt_changed_ = batt_changed;
    set_dirty();
}

bool BatteryTextField::on_key(KeyEvent key) {
    if (key == KeyEvent::Select && on_select) {
        on_select();
        return true;
    }
    return false;
}

bool BatteryTextField::on_touch(TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
        return true;
    }
    if (event.type == TouchEvent::Type::End && on_select) {
        on_select();
        return true;
    }
    return false;
}

/* NumberField ***********************************************************/

NumberField::NumberField(
    Point parent_pos,
    int length,
    range_t range,
    int32_t step,
    char fill_char,
    bool can_loop)
    : Widget{{parent_pos, {8 * length, 16}}},
      range{range},
      step{step},
      length_{length},
      fill_char{fill_char},
      can_loop{can_loop} {
    set_focusable(true);
}

int32_t NumberField::value() const {
    return value_;
}

void NumberField::getAccessibilityText(std::string& result) {
    result = to_string_dec_int(value_);
}
void NumberField::getWidgetName(std::string& result) {
    result = "NumberField";
}

void NumberField::set_value(int32_t new_value, bool trigger_change) {
    const int32_t lo = range.first;
    const int32_t hi = range.second;

    // Helper: floor-div for negatives
    auto floordiv = [](int64_t a, int64_t b) -> int64_t {  // b > 0
        int64_t q = a / b;
        int64_t r = a % b;
        return (r < 0) ? (q - 1) : q;
    };
    // Helper: positive modulo
    auto posmod = [](int64_t a, int64_t m) -> int64_t {  // m > 0
        int64_t r = a % m;
        return (r < 0) ? (r + m) : r;
    };

    if (can_loop) {
        // number of discrete positions
        const int64_t count = (int64_t)(hi - lo) / step + 1;

        // map value -> step index (floor so negatives behave)
        int64_t idx = floordiv((int64_t)new_value - lo, step);

        // wrap index
        idx = posmod(idx, count);

        // rebuild value
        new_value = (int32_t)(lo + idx * step);
    } else {
        new_value = clip(new_value, lo, hi);
        // optionally snap to step here too
        int64_t idx = floordiv((int64_t)new_value - lo, step);
        new_value = (int32_t)(lo + idx * step);
    }

    // set final value if needed
    if (new_value != value()) {
        value_ = new_value;
        if (on_change && trigger_change) on_change(value_);
        set_dirty();
    }
}

void NumberField::set_range(const int32_t min, const int32_t max) {
    range.first = min;
    range.second = max;
    set_value(value(), false);
}

void NumberField::set_step(const int32_t new_step) {
    step = new_step;
}

void NumberField::paint(Painter& painter) {
    const auto text = to_string_dec_int(value_, length_, fill_char);

    const Style& s = style();
    const bool focused = has_focus();
    const Style paint_style = focused ? focused_field_style(s.font) : s;
    const Rect r = screen_rect();

    painter.draw_string(
        r.location(),
        paint_style,
        text);

    // This field paints no background, so the underline only goes where the value redraws it on blur.
    const Rect cell = printed_rect(r.location(), s.font, text);
    if (focused && (r.height() >= 16) && (cell.right() >= r.right()) && (cell.bottom() >= r.bottom())) {
        paint_underline(painter, r, accent_for(s));
    }
}

bool NumberField::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            on_select(*this);
            return true;
        } else {
            return on_encoder(1);
        }
    }

    return false;
}

bool NumberField::on_encoder(const EncoderEvent delta) {
    int32_t old_value = value();
    set_value(value() + (delta * step));

    if (on_wrap) {
        if ((delta > 0) && (value() < old_value))
            on_wrap(1);
        else if ((delta < 0) && (value() > old_value))
            on_wrap(-1);
    }
    return true;
}

bool NumberField::on_keyboard(const KeyboardEvent key) {
    if (key == 10) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }
    if (key == '+' || key == ' ') {
        return on_encoder(1);
    }
    if (key == '-' || key == 8) {
        return on_encoder(-1);
    }
    return false;
}

bool NumberField::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
    }
    return true;
}

/* FloatField ***********************************************************/

FloatField::FloatField(
    Point parent_pos,
    int length,
    range_t range,
    float step,
    char fill_char,
    bool can_loop,
    uint8_t precision_)
    : Widget{{parent_pos, {8 * length, 16}}},
      range{range},
      step{step},
      length_{length},
      fill_char{fill_char},
      can_loop{can_loop},
      precision{precision_} {
    set_focusable(true);
}

float FloatField::value() const {
    return value_;
}

void FloatField::getAccessibilityText(std::string& result) {
    result = to_string_decimal(value_, precision);
}
void FloatField::getWidgetName(std::string& result) {
    result = "FloatField";
}

void FloatField::set_value(float new_value, bool trigger_change) {
    const float lo = range.first;
    const float hi = range.second;

    if (can_loop) {
        if (new_value > hi)
            new_value = lo;
        else if (new_value < lo)
            new_value = hi;
    }
    new_value = clip(new_value, lo, hi);

    // set final value if needed
    if (new_value != value_) {
        value_ = new_value;
        if (on_change && trigger_change) on_change(value_);
        set_dirty();
    }
}

void FloatField::set_range(const float min, const float max) {
    range.first = min;
    range.second = max;
    set_value(value_, false);
}

void FloatField::set_step(const float new_step) {
    step = new_step;
}

void FloatField::paint(Painter& painter) {
    auto text = to_string_decimal(value_, precision);
    const Style& s = style();
    const bool focused = has_focus();
    const Style paint_style = focused ? focused_field_style(s.font) : s;
    // clip to widget size
    const auto r = screen_rect();
    auto label_r = fixed_text_size(s.font, text.length());
    size_t max_chars = (r.width()) / s.font.char_width();
    if (label_r.width() > r.width()) {
        text = text.substr(0, max_chars);
    }
    size_t padneeded = max_chars - text.length();
    if (padneeded > 0 && fill_char) {
        std::string filler(padneeded, fill_char);
        text = filler + text;
    }

    const bool underline = focused && (r.height() >= 16);
    const Rect area{r.left(), r.top(), r.width(), r.height() - (underline ? 1 : 0)};
    painter.fill_rectangle_except(area, printed_rect(r.location(), s.font, text), paint_style.background);
    painter.draw_string(
        r.location(),
        paint_style,
        text);
    if (underline) {
        paint_underline(painter, r, accent_for(s));
    }
}

bool FloatField::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            on_select(*this);
            return true;
        } else {
            return on_encoder(1);
        }
    }
    return false;
}

bool FloatField::on_encoder(const EncoderEvent delta) {
    float old_value = value_;
    set_value(value() + (delta * step));

    if (on_wrap) {
        if ((delta > 0) && (value_ < old_value))
            on_wrap(1);
        else if ((delta < 0) && (value_ > old_value))
            on_wrap(-1);
    }
    return true;
}

bool FloatField::on_keyboard(const KeyboardEvent key) {
    if (key == 10) {
        if (on_select) {
            on_select(*this);
            return true;
        }
    }
    if (key == '+' || key == ' ') {
        return on_encoder(1);
    }
    if (key == '-' || key == 8) {
        return on_encoder(-1);
    }
    return false;
}

bool FloatField::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        focus();
    }
    return true;
}

/* SymField **************************************************************/

SymField::SymField(
    Point parent_pos,
    size_t length,
    Type type,
    bool explicit_edits)
    : Widget{{parent_pos, {char_width * (int)length, 16}}},
      type_{type},
      explicit_edits_{explicit_edits} {
    if (length == 0)
        length = 1;

    selected_ = length - 1;
    value_.resize(length);

    switch (type) {
        case Type::Oct:
            set_symbol_list("01234567");
            break;

        case Type::Dec:
            set_symbol_list("0123456789");
            break;

        case Type::Hex:
            set_symbol_list("0123456789ABCDEF");
            break;

        case Type::Alpha:
            set_symbol_list(" 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ");
            break;

        default:
            set_symbol_list("01");
            break;
    }

    set_focusable(true);
}

SymField::SymField(
    Point parent_pos,
    size_t length,
    std::string symbol_list,
    bool explicit_edits)
    : SymField{parent_pos, length, Type::Custom, explicit_edits} {
    set_symbol_list(std::move(symbol_list));
}

char SymField::get_symbol(size_t index) const {
    if (index >= value_.length())
        return 0;

    return value_[index];
}

void SymField::set_symbol(size_t index, char symbol) {
    if (index >= value_.length())
        return;

    set_symbol_internal(index, ensure_valid(symbol));
}

size_t SymField::get_offset(size_t index) const {
    if (index >= value_.length())
        return 0;

    // NB: Linear search - symbol lists are small.
    return symbols_.find(value_[index]);
}

void SymField::set_offset(size_t index, size_t offset) {
    if (index >= value_.length() || offset >= symbols_.length())
        return;

    set_symbol_internal(index, symbols_[offset]);
}

void SymField::set_symbol_list(std::string symbol_list) {
    if (symbol_list.length() == 0)
        return;

    symbols_ = std::move(symbol_list);
    ensure_all_symbols();
}

void SymField::set_value(uint64_t value) {
    auto v = value;
    uint8_t radix = get_radix();

    for (int i = value_.length() - 1; i >= 0; --i) {
        uint8_t temp = v % radix;
        value_[i] = uint_to_char(temp, radix);
        v /= radix;
    }

    if (on_change)
        on_change(*this);
}

void SymField::set_value(std::string_view value) {
    // Is new value too long?
    // TODO: Truncate instead? Which end?
    if (value.length() > value_.length())
        return;

    // Left-align the string in the field, padding the remainder on the right. The only
    // caller that passes a string is APRS TX (its source/dest callsigns), which must
    // stay left-aligned. On load the stored value has its trailing pad trimmed, so
    // right-aligning it turned "DEST" into "  DEST" and produced an invalid frame (#3299).
    auto right_padding = value_.length() - value.length();
    value_ = std::string{value} + std::string(static_cast<size_t>(right_padding), '\0');
    ensure_all_symbols();
}

uint64_t SymField::to_integer() const {
    uint64_t v = 0;
    uint64_t mul = 1;
    uint8_t radix = get_radix();

    for (int i = value_.length() - 1; i >= 0; --i) {
        auto temp = char_to_uint(value_[i], radix);
        v += temp * mul;
        mul *= radix;
    }

    return v;
}

const std::string& SymField::to_string() const {
    return value_;
}

void SymField::getAccessibilityText(std::string& result) {
    result = value_;
}
void SymField::getWidgetName(std::string& result) {
    result = "SymField";
}
void SymField::paint(Painter& painter) {
    const Rect r = screen_rect();
    Point p = r.location();
    const Style& s = style();
    const auto& chrome = Theme::chrome();
    const bool focused = has_focus();
    const Color accent = accent_for(s);

    for (size_t n = 0; n < value_.length(); n++) {
        auto c = value_[n];
        MutableStyle paint_style{s};

        // Only highlight while focused.
        if (focused) {
            // Focused: every character in accent on canvas; the one the encoder edits is an inverse block.
            paint_style.background = chrome.canvas;
            paint_style.foreground = chrome.accent;

            if ((n == selected_) && (editing_ || !explicit_edits_)) {
                // The encoder changes this character (while editing, or whenever focused with implicit
                // edits): inverse block.
                paint_style.background = accent;
                paint_style.foreground = Color::black();
            }
        }

        painter.draw_char(p, paint_style, c);
        p += {8, 0};
    }

    // Only when the glyph cells cover the bottom row, so redrawing on blur erases the underline.
    if (focused && (r.height() >= 16) && (s.font.line_height() >= r.height()) && (s.font.char_width() >= 8)) {
        paint_underline(painter, r, accent);
    }
}

bool SymField::on_key(KeyEvent key) {
    // If explicit edits are enabled, only Select is handled when not in edit mode.
    if (explicit_edits_ && !editing_) {
        switch (key) {
            case KeyEvent::Select:
                editing_ = true;
                set_dirty();
                return true;

            default:
                return false;
        }
    }

    switch (key) {
        case KeyEvent::Select:
            editing_ = !editing_;
            set_dirty();
            return true;

        case KeyEvent::Left:
            if (selected_ > 0) {
                selected_--;
                set_dirty();
                return true;
            }
            break;

        case KeyEvent::Right:
            if (selected_ < (value_.length() - 1)) {
                selected_++;
                set_dirty();
                return true;
            }
            break;

        case KeyEvent::Up:
            if (editing_) {
                on_encoder(1);
                return true;
            }
            break;

        case KeyEvent::Down:
            if (editing_) {
                on_encoder(-1);
                return true;
            }
            break;

        default:
            break;
    }

    return false;
}

bool SymField::on_encoder(EncoderEvent delta) {
    if (explicit_edits_ && !editing_)
        return false;

    // TODO: Wrapping or carrying might be nice.
    int offset = get_offset(selected_) + delta;

    offset = clip<int>(offset, 0, symbols_.length() - 1);
    set_offset(selected_, offset);

    return true;
}

bool SymField::on_touch(TouchEvent event) {
    if (event.type == TouchEvent::Type::Start)
        focus();

    return true;
}

char SymField::ensure_valid(char symbol) const {
    // NB: Linear search - symbol lists are small.
    auto pos = symbols_.find(symbol);
    return pos != std::string::npos ? symbol : symbols_[0];
}

void SymField::ensure_all_symbols() {
    auto temp = value_;

    for (auto& c : value_)
        c = ensure_valid(c);

    if (temp != value_) {
        if (on_change)
            on_change(*this);
        set_dirty();
    }
}

void SymField::set_symbol_internal(size_t index, char symbol) {
    if (value_[index] == symbol)
        return;

    value_[index] = symbol;
    if (on_change)
        on_change(*this);
    set_dirty();
}

uint8_t SymField::get_radix() const {
    switch (type_) {
        case Type::Oct:
            return 8;
        case Type::Dec:
            return 10;
        case Type::Hex:
            return 16;
        default:
            return 0;
    }
}

/* Waveform **************************************************************/

Waveform::Waveform(
    Rect parent_rect,
    int16_t* data,
    uint32_t length,
    uint32_t offset,
    bool digital,
    Color color,
    bool clickable)
    : Widget{parent_rect},
      data_{data},
      length_{length},
      offset_{offset},
      digital_{digital},
      color_{color},
      clickable_{clickable} {
    if (clickable) {
        set_focusable(true);
        // previous_data.resize(length_, 0);
    }
}

void Waveform::set_cursor(const uint32_t i, const int16_t position) {
    if (i < 2) {
        if (position != cursors[i]) {
            cursors[i] = position;
            set_dirty();
        }
        show_cursors = true;
    }
}

void Waveform::set_offset(const uint32_t new_offset) {
    if (new_offset != offset_) {
        offset_ = new_offset;
        set_dirty();
    }
}

void Waveform::set_length(const uint32_t new_length) {
    if (new_length != length_) {
        length_ = new_length;
        set_dirty();
    }
}

bool Waveform::is_paused() const {
    return paused_;
}

void Waveform::set_paused(bool paused) {
    paused_ = paused;
    if (!paused) {
        if_ever_painted_pause = false;
    }
    set_dirty();
}

bool Waveform::is_clickable() const {
    return clickable_;
}

void Waveform::getAccessibilityText(std::string& result) {
    result = paused_ ? "paused waveform" : "waveform";
}

void Waveform::getWidgetName(std::string& result) {
    result = "Waveform";
}

bool Waveform::on_key(const KeyEvent key) {
    if (!clickable_) return false;

    if (key == KeyEvent::Select) {
        set_paused(!paused_);
        if (on_select) {
            on_select(*this);
        }
        return true;
    }
    return false;
}

bool Waveform::on_keyboard(const KeyboardEvent key) {
    if (!clickable_) return false;

    if (key == 32 || key == 10) {
        set_paused(!paused_);
        if (on_select) {
            on_select(*this);
        }
        return true;
    }
    return false;
}

bool Waveform::on_touch(const TouchEvent event) {
    if (!clickable_) return false;

    switch (event.type) {
        case TouchEvent::Type::Start:
            focus();
            return true;

        case TouchEvent::Type::End:
            set_paused(!paused_);
            if (on_select) {
                on_select(*this);
            }
            return true;

        default:
            return false;
    }
}

void Waveform::set_data(int16_t* new_data) {
    if (new_data != data_) {
        data_ = new_data;
        set_dirty();
    }
}

void Waveform::paint(Painter& painter) {
    // previously it's upside down , low level is up and high level is down, which doesn't make sense,
    // if that was made for a reason, feel free to revert.

    if (paused_) {
        // TODO: this is bad: that it still enter this func and still consume resources.
        //  even do a if(paused_) return; comsume too, but not that much.

        if (dirty() && !if_ever_painted_pause) {
            // clear
            painter.fill_rectangle_unrolled8(screen_rect(), Theme::getInstance()->bg_darkest->background);

            // draw "WF HIDDEN" text
            const auto r = screen_rect();
            painter.draw_string(
                {r.center().x() - 24, r.center().y() - 8},
                style(),
                "WF HIDDEN");
            if_ever_painted_pause = true;
        }

        if (show_cursors) {
            for (uint32_t n = 0; n < 2; n++) {
                painter.draw_vline(
                    Point(std::min(screen_rect().size().width(), (int)cursors[n]), screen_rect().location().y()),
                    screen_rect().size().height(),
                    cursor_colors[n]);
            }
        }

        return;
    }

    // not paused
    size_t n;
    Coord y, y_offset = screen_rect().location().y();
    Coord prev_x = screen_rect().location().x(), prev_y;
    float x, x_inc;
    Dim h = screen_rect().size().height();
    const float y_scale = (float)(h - 1) / 65536.0;
    int16_t* data_start = data_ + offset_;

    // Clear
    painter.fill_rectangle_unrolled8(screen_rect(), Theme::getInstance()->bg_darkest->background);

    if (!length_) return;

    x_inc = (float)screen_rect().size().width() / length_;

    if (digital_) {
        // Digital waveform: each value is an horizontal line
        x = 0;
        h--;
        for (n = 0; n < length_; n++) {
            y = *(data_start++) ? 0 : h;

            if (n) {
                if (y != prev_y)
                    painter.draw_vline({(Coord)x, y_offset}, h, color_);
            }

            painter.draw_hline({(Coord)x, y_offset + y}, ceil(x_inc), color_);

            prev_y = y;
            x += x_inc;
        }
    } else {
        // Analog waveform: each value is a point's Y coordinate
        x = prev_x + x_inc;
        h /= 2;

        prev_y = y_offset + h - (*(data_start++) * y_scale);
        for (n = 1; n < length_; n++) {
            y = y_offset + h - (*(data_start++) * y_scale);
            display.draw_line({prev_x, prev_y}, {(Coord)x, y}, color_);

            prev_x = x;
            prev_y = y;
            x += x_inc;
        }
    }

    // Cursors
    if (show_cursors) {
        for (n = 0; n < 2; n++) {
            painter.draw_vline(
                Point(std::min(screen_rect().size().width(), (int)cursors[n]), y_offset),
                screen_rect().size().height(),
                cursor_colors[n]);
        }
    }

    // focused highlight border
    if (clickable_ && has_focus()) {
        painter.draw_rectangle(
            screen_rect(),
            Theme::getInstance()->fg_light->foreground);
    }
}

/* GraphEq  *************************************************************/

GraphEq::GraphEq(
    Rect parent_rect,
    bool clickable)
    : Widget{parent_rect},
      clickable_{clickable},
      bar_heights(NUM_BARS, 0),
      prev_bar_heights(NUM_BARS, 0) {
    if (clickable) {
        set_focusable(true);
        // previous_data.resize(length_, 0);
    }
}

void GraphEq::set_parent_rect(const Rect new_parent_rect) {
    Widget::set_parent_rect(new_parent_rect);
    calculate_params();
}

void GraphEq::calculate_params() {
    y_top = screen_rect().top();
    RENDER_HEIGHT = parent_rect().height();
    BAR_WIDTH = (parent_rect().width() - (BAR_SPACING * (NUM_BARS - 1))) / NUM_BARS;
    HORIZONTAL_OFFSET = screen_rect().left();
}

bool GraphEq::is_paused() const {
    return paused_;
}

void GraphEq::set_paused(bool paused) {
    paused_ = paused;
    needs_background_redraw = true;
    set_dirty();
}

bool GraphEq::is_clickable() const {
    return clickable_;
}

void GraphEq::getAccessibilityText(std::string& result) {
    result = paused_ ? "paused GraphEq" : "GraphEq";
}

void GraphEq::getWidgetName(std::string& result) {
    result = "GraphEq";
}

bool GraphEq::on_key(const KeyEvent key) {
    if (!clickable_) return false;

    if (key == KeyEvent::Select) {
        set_paused(!paused_);
        if (on_select) {
            on_select(*this);
        }
        return true;
    }
    return false;
}

bool GraphEq::on_keyboard(const KeyboardEvent key) {
    if (!clickable_) return false;

    if (key == 32 || key == 10) {
        set_paused(!paused_);
        if (on_select) {
            on_select(*this);
        }
        return true;
    }
    return false;
}

bool GraphEq::on_touch(const TouchEvent event) {
    if (!clickable_) return false;

    switch (event.type) {
        case TouchEvent::Type::Start:
            focus();
            return true;

        case TouchEvent::Type::End:
            set_paused(!paused_);
            if (on_select) {
                on_select(*this);
            }
            return true;

        default:
            return false;
    }
}

void GraphEq::set_theme(Color base_color_, Color peak_color_) {
    base_color = base_color_;
    peak_color = peak_color_;
    set_dirty();
}

void GraphEq::update_audio_spectrum(const AudioSpectrum& spectrum) {
    const float bin_frequency_size = 48000.0f / 128;
    bool changed = false;

    for (int bar = 0; bar < NUM_BARS; bar++) {
        float start_freq = FREQUENCY_BANDS[bar];
        float end_freq = FREQUENCY_BANDS[bar + 1];

        int start_bin = std::max(1, (int)(start_freq / bin_frequency_size));
        int end_bin = std::min(127, (int)(end_freq / bin_frequency_size));

        if (start_bin >= end_bin) {
            end_bin = start_bin + 1;
        }

        float total_energy = 0;
        int bin_count = 0;

        for (int bin = start_bin; bin <= end_bin; bin++) {
            total_energy += spectrum.db[bin];
            bin_count++;
        }

        float avg_db = bin_count > 0 ? (total_energy / bin_count) : 0;

        // Manually boost highs for better visual balance
        float treble_boost = 1.0f;
        if (bar == 10)
            treble_boost = 1.7f;
        else if (bar >= 9)
            treble_boost = 1.3f;
        else if (bar >= 7)
            treble_boost = 1.3f;

        // Mid emphasis for a V-shape effect
        float mid_boost = 1.0f;
        if (bar == 4 || bar == 5 || bar == 6) mid_boost = 1.2f;

        float amplified_db = avg_db * treble_boost * mid_boost;

        if (amplified_db > 255) amplified_db = 255;

        float band_scale = 1.0f;
        int target_height = (amplified_db * RENDER_HEIGHT * band_scale) / 255;

        if (target_height > RENDER_HEIGHT) {
            target_height = RENDER_HEIGHT;
        }

        // Adjusted to look nice to my eyes
        float rise_speed = 0.8f;
        float fall_speed = 1.0f;

        const ui::Dim previous_height = bar_heights[bar];
        if (target_height > bar_heights[bar]) {
            bar_heights[bar] = bar_heights[bar] * (1.0f - rise_speed) + target_height * rise_speed;
        } else {
            bar_heights[bar] = bar_heights[bar] * (1.0f - fall_speed) + target_height * fall_speed;
        }
        if (bar_heights[bar] != previous_height) changed = true;
    }
    if (changed) set_dirty();
}

void GraphEq::paint(Painter& painter) {
    if (!drawn()) return;
    if (!is_calculated) {  // calc positions first
        calculate_params();
        is_calculated = true;
    }
    if (needs_background_redraw) {
        painter.fill_rectangle(screen_rect(), Theme::getInstance()->bg_darkest->background);
        needs_background_redraw = false;
    }
    if (paused_) {
        return;
    }
    const int num_segments = RENDER_HEIGHT / SEGMENT_HEIGHT;
    uint16_t bottom = screen_rect().bottom();
    for (int bar = 0; bar < NUM_BARS; bar++) {
        int x = HORIZONTAL_OFFSET + bar * (BAR_WIDTH + BAR_SPACING);
        int active_segments = (bar_heights[bar] * num_segments) / RENDER_HEIGHT;

        if (prev_bar_heights[bar] > active_segments) {
            int clear_height = (prev_bar_heights[bar] - active_segments) * SEGMENT_HEIGHT;
            int clear_y = bottom - prev_bar_heights[bar] * SEGMENT_HEIGHT;
            painter.fill_rectangle({x, clear_y, BAR_WIDTH, clear_height}, Theme::getInstance()->bg_darkest->background);
        }

        for (int seg = 0; seg < active_segments; seg++) {
            int y = bottom - (seg + 1) * SEGMENT_HEIGHT;
            if (y < y_top) break;

            Color segment_color = (seg >= active_segments - 2 && seg < active_segments) ? peak_color : base_color;
            painter.fill_rectangle({x, y, BAR_WIDTH, SEGMENT_HEIGHT - 1}, segment_color);
        }
        prev_bar_heights[bar] = active_segments;
    }
}

/* VuMeter **************************************************************/

VuMeter::VuMeter(
    Rect parent_rect,
    uint32_t LEDs,
    bool show_max)
    : Widget{parent_rect},
      LEDs_{LEDs},
      show_max_{show_max} {
    // set_focusable(false);
    LED_height = std::max(1UL, parent_rect.size().height() / LEDs);
    split = 256 / LEDs;
}

void VuMeter::set_value(const uint32_t new_value) {
    if ((new_value != value_) && (new_value < 256)) {
        value_ = new_value;
        set_dirty();
    }
}

void VuMeter::set_mark(const uint32_t new_mark) {
    if ((new_mark != mark) && (new_mark < 256)) {
        mark = new_mark;
        set_dirty();
    }
}

void VuMeter::paint(Painter& painter) {
    uint32_t bar;
    Color color;
    bool lit = false;
    uint32_t bar_level;
    Point pos = screen_rect().location();
    Dim width = screen_rect().size().width() - 4;
    Dim height = screen_rect().size().height();
    Dim bottom = pos.y() + height;
    Coord marks_x = pos.x() + width;

    if (value_ != prev_value) {
        bar_level = LEDs_ - ((value_ + 1) / split);

        // Draw LEDs
        for (bar = 0; bar < LEDs_; bar++) {
            if (bar >= bar_level)
                lit = true;

            if (bar == 0)
                color = lit ? Theme::getInstance()->fg_red->foreground : Theme::getInstance()->bg_dark->background;
            else if (bar == 1)
                color = lit ? Theme::getInstance()->fg_orange->foreground : Theme::getInstance()->bg_dark->background;
            else if ((bar == 2) || (bar == 3))
                color = lit ? Theme::getInstance()->fg_yellow->foreground : Theme::getInstance()->bg_dark->background;
            else
                color = lit ? Theme::getInstance()->fg_green->foreground : Theme::getInstance()->bg_dark->background;

            painter.fill_rectangle({pos.x(), pos.y() + (Coord)(bar * (LED_height + 1)), width, (Coord)LED_height}, color);
        }
        prev_value = value_;
    }

    // Update max level
    if (show_max_) {
        if (value_ > max) {
            max = value_;
            hold_timer = 30;  // 0.5s @ 60Hz
        } else {
            if (hold_timer) {
                hold_timer--;
            } else {
                if (max) max--;  // Let it drop
            }
        }

        // Draw max level
        if (max != prev_max) {
            painter.draw_hline({marks_x, bottom - (height * prev_max) / 256}, 8, Theme::getInstance()->bg_darkest->background);
            painter.draw_hline({marks_x, bottom - (height * max) / 256}, 8, Theme::getInstance()->bg_darkest->foreground);
            if (prev_max == mark)
                prev_mark = 0;  // Force mark refresh
            prev_max = max;
        }
    }

    // Draw mark (forced refresh)
    if (mark) {
        painter.draw_hline({marks_x, bottom - (height * prev_mark) / 256}, 8, Theme::getInstance()->bg_darkest->background);
        painter.draw_hline({marks_x, bottom - (height * mark) / 256}, 8, Theme::getInstance()->fg_medium->foreground);
        prev_mark = mark;
    }
}

} /* namespace ui */
