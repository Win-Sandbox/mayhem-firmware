/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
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

#include "baseband_api.hpp"
#include "portapack_persistent_memory.hpp"
#include "file_path.hpp"
#include "audio.hpp"

#include "acars_app.hpp"
using namespace portapack;

#include "string_format.hpp"
#include "utility.hpp"

namespace ui::external_app::acars_rx {

// ACARS (ARINC 618) frame body layout (0-based offsets after SYN/SYN/SOH):
//   [0]          Mode byte          (e.g. '2')
//   [1..7]       Aircraft reg       (7 chars, left-padded with '.' or ' ')
//   [8]          Technical ACK      (0x15 NAK, or printable ack char)
//   [9..10]      Label              (2 chars; second char 0x7F -> 'd')
//   [11]         Block ID           ('0'..'9' downlink, 'A'..'Z' uplink)
//   [12]         Block start        (STX 0x02 with body, ETX 0x03 empty body)
//   [13..N-2]    Body (downlink: [13..16] msg num, [17..22] flight id, [23..] text)
//   [N-1]        Block end          (ETX 0x03 final, ETB 0x17 continuation)
//   Followed by 2 CRC-16/CCITT bytes (poly 0x8408, reflected, LSB first).
//
// Minimum frame text length (fixed header) before the CRC bytes.
static constexpr std::string::size_type kAcarsHeaderLen = 13;

// Reflected CRC-16/CCITT (poly 0x8408), as used by ACARS. Fed over the frame
// text and the two CRC bytes; a zero residue means the frame is good.
static uint16_t acars_crc_update(uint16_t crc, uint8_t b) {
    crc ^= b;
    for (int i = 0; i < 8; ++i)
        crc = (crc & 1) ? static_cast<uint16_t>((crc >> 1) ^ 0x8408) : static_cast<uint16_t>(crc >> 1);
    return crc;
}

static void sanitize_ascii(std::string& s) {
    for (char& c : s) {
        const uint8_t u = static_cast<uint8_t>(c);
        if (u < 0x20 || u == 0x7F)
            c = ' ';
    }
}

static char sanitize_field_char(char c) {
    const uint8_t u = static_cast<uint8_t>(c);
    if (u == 0x15)
        return '!';  // NAK
    return (u >= 0x20 && u < 0x7F) ? c : '-';
}

static const char* oooi_tag(const std::string& label) {
    if (label.size() != 2 || label[0] != 'Q')
        return "";
    switch (label[1]) {
        case 'A':
        case 'P':
            return "OUT";
        case 'B':
        case 'Q':
            return "OFF";
        case 'C':
        case 'R':
            return "ON";
        case 'D':
        case 'S':
            return "IN";
        default:
            return "";
    }
}

AcarsDecoded acars_decode(const std::string& raw, uint8_t crc0, uint8_t crc1) {
    AcarsDecoded result;
    if (raw.size() < kAcarsHeaderLen) {
        result.txt = "ACARS message too short (" + to_string_dec_uint(raw.size()) +
                     " bytes, need " + to_string_dec_uint(kAcarsHeaderLen) + ")";
        return result;
    }

    // Verify CRC over the frame text plus both received CRC bytes (residue 0).
    uint16_t crc = 0x0000;
    for (char c : raw)
        crc = acars_crc_update(crc, static_cast<uint8_t>(c));
    crc = acars_crc_update(crc, crc0);
    crc = acars_crc_update(crc, crc1);
    result.crc_ok = (crc == 0);

    // Strip the odd-parity bit for display of the 7-bit text fields.
    std::string t = raw;
    for (auto& c : t)
        c = static_cast<char>(static_cast<uint8_t>(c) & 0x7f);

    const size_t n = t.size();
    result.mode = t[0];
    result.ack = t[8];
    result.reg = t.substr(1, 7);
    sanitize_ascii(result.reg);
    // The registration is right-justified in a 7-char field, padded with dots (and
    // sometimes spaces) on the left; drop the padding on both ends.
    const size_t first = result.reg.find_first_not_of(". ");
    const size_t last = result.reg.find_last_not_of(". ");
    result.reg = (first == std::string::npos) ? std::string{} : result.reg.substr(first, last - first + 1);

    result.label = t.substr(9, 2);
    if (static_cast<uint8_t>(result.label[1]) == 0x7F)
        result.label[1] = 'd';  // "_" + DEL: general response
    sanitize_ascii(result.label);

    result.block_id = t[11];
    result.etb = (static_cast<uint8_t>(t[n - 1]) == 0x17);

    const bool downlink = result.from_aircraft();
    const uint8_t block_start = static_cast<uint8_t>(t[12]);
    size_t k = 13;  // uplink text, or the message number of a downlink

    // Validate block start: 0x02 (STX) carries a body, 0x03 (ETX) is empty-text.
    if (block_start == 0x02) {
        if (downlink) {
            if (n >= 17) {
                result.msg_num = t.substr(13, 4);
                sanitize_ascii(result.msg_num);
            }
            if (n >= 23) {
                result.flight_id = t.substr(17, 6);
                sanitize_ascii(result.flight_id);
            }
            k = 23;  // downlink text begins after message number + flight id
        }
        // Free text runs from k to the byte before the ETX/ETB terminator.
        if (n > k + 1) {
            result.txt = t.substr(k, n - 1 - k);
            sanitize_ascii(result.txt);
        }
    } else if (block_start != 0x03) {
        if (downlink && n >= 17) {
            result.msg_num = t.substr(13, 4);
            sanitize_ascii(result.msg_num);
        }
    }
    return result;
}

void ACARSLogger::log_str(std::string msg) {
    log_file.write_entry(msg);
}

namespace {

// Trim the dot/space padding ACARS puts on fixed-width fields.
std::string trim_pad(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '.'))
        s.pop_back();
    return s;
}

// The one-line header shown before a message, most important field first: CRC verdict,
// direction, label and (downlink) message number.
std::string message_head(const AcarsDecoded& d) {
    std::string head = d.crc_ok ? (d.fec_repaired ? "FEC " : "OK ") : "BAD ";
    head += d.from_aircraft() ? "> " : "< ";
    head += d.label;
    const std::string num = trim_pad(d.msg_num);
    if (!num.empty())
        head += " " + num;
    const char* oooi = oooi_tag(d.label);
    if (oooi[0] != '\0') {
        head += " ";
        head += oooi;
    }
    return head;
}

// The same style with a different pen: green for a good CRC, red for a bad one.
Style tinted(const Style& s, const Color& c) {
    return Style{s.font, s.background, c};
}

}  // namespace

void AcarsRecent::update(const AcarsDecoded& d) {
    count++;
    last_seen = rtc_time::now();
    const std::string f = trim_pad(d.flight_id);
    if (!f.empty())
        flight = f;
    if (!d.label.empty())
        label = d.label;
}

AcarsSettingsView::AcarsSettingsView(NavigationView& nav, AcarsSettings& settings)
    : settings_{settings} {
    add_children({&check_log, &check_small_font, &button_save});
    check_log.set_value(settings_.enable_log);
    check_small_font.set_value(settings_.small_font);
    button_save.on_select = [this, &nav](Button&) {
        settings_.enable_log = check_log.value();
        settings_.small_font = check_small_font.value();
        nav.pop();
    };
}

AcarsMessagesView::AcarsMessagesView(NavigationView& nav, const AcarsMessages& messages, const AcarsRecent::Key key, const std::string& title, const Style* style)
    : nav_{nav}, messages_{messages}, key_{key}, title_{title} {
    set_focusable(true);
    set_style(style);
}

void AcarsMessagesView::focus() {
    View::focus();
}

size_t AcarsMessagesView::for_each_line(const size_t columns, const std::function<void(size_t, const std::string&, bool)>& line) const {
    size_t n = 0;
    for (const auto& m : messages_) {
        if (m.key != key_)
            continue;
        line(n++, to_string_datetime(m.time, HMS) + " " + m.head, m.crc_ok);
        for (size_t pos = 0; pos < m.text.size(); pos += columns)
            line(n++, m.text.substr(pos, columns), m.crc_ok);
        line(n++, std::string{}, m.crc_ok);  // blank line separates messages
    }
    return n;
}

void AcarsMessagesView::paint(Painter& painter) {
    const auto s = style();
    const auto r = screen_rect();
    painter.fill_rectangle(r, s.background);
    const size_t columns = r.width() / s.font.char_width();
    const int32_t rows = r.height() / s.font.line_height();

    const int32_t total = for_each_line(columns, [](size_t, const std::string&, bool) {});
    if (total == 0) {
        painter.draw_string(r.location(), s, "No messages yet");
        return;
    }
    if (scroll_ > total - rows) scroll_ = total - rows;
    if (scroll_ < 0) scroll_ = 0;

    for_each_line(columns, [&](size_t n, const std::string& text, bool crc_ok) {
        const int32_t row = (int32_t)n - scroll_;
        if (row >= 0 && row < rows)
            painter.draw_string({r.left(), (Coord)(r.top() + row * s.font.line_height())},
                                tinted(s, crc_ok ? Color::green() : Color::red()), text);
    });
}

void AcarsMessagesView::scroll(const int32_t delta) {
    scroll_ += delta;
    set_dirty();
}

bool AcarsMessagesView::on_key(const KeyEvent key) {
    switch (key) {
        case KeyEvent::Up:
            scroll(-1);
            return true;
        case KeyEvent::Down:
            scroll(1);
            return true;
        case KeyEvent::Left:
            nav_.pop();
            return true;
        default:
            return View::on_key(key);
    }
}

bool AcarsMessagesView::on_encoder(const EncoderEvent delta) {
    scroll(delta);
    return true;
}

AcarsDetailView::AcarsDetailView(const AcarsMessages& messages)
    : messages_{messages} {
    add_children({&button_messages, &button_done});
    button_messages.on_select = [this](Button&) {
        if (on_messages)
            on_messages();
    };
    button_done.on_select = [this](Button&) {
        if (on_close)
            on_close();
    };
}

void AcarsDetailView::set_entry(const AcarsRecent& entry) {
    entry_ = entry;
    set_dirty();
}

void AcarsDetailView::focus() {
    button_done.focus();
}

void AcarsDetailView::paint(Painter& painter) {
    View::paint(painter);
    const auto s = style();
    const auto r = screen_rect();
    const size_t columns = r.width() / s.font.char_width();
    const Dim height = s.font.line_height();
    Coord y = r.top();
    auto line = [&](const std::string& text, const Style& ls) {
        painter.draw_string({r.left(), y}, ls, text.substr(0, columns));
        y += height;
    };

    // Fixed fields, most important first, two to a line where they fit.
    std::string reg = entry_.reg;
    reg.resize(8, ' ');
    std::string flight = entry_.flight;
    flight.resize(8, ' ');
    line("Reg " + reg + " Flt " + flight, s);
    line("Lbl " + entry_.label + "  Msgs " + to_string_dec_uint(entry_.count), s);
    line("Last " + to_string_datetime(entry_.last_seen, HMS), s);

    // The last messages, wrapped and coloured by CRC, blank line between, as far as there is
    // room above the buttons; all of them under Messages.
    const Coord bottom = r.top() + button_done.parent_rect().top() - height;
    for (const auto& m : messages_) {
        if (m.key != entry_.key())
            continue;
        const Style ms = tinted(s, m.crc_ok ? Color::green() : Color::red());
        const std::string text = m.head + " " + m.text;
        for (size_t pos = 0; pos < text.size() && y < bottom; pos += columns)
            line(text.substr(pos, columns), ms);
        y += height / 2;  // blank gap separates messages
        if (y >= bottom)
            break;
    }
}

ACARSAppView::ACARSAppView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_acars);

    add_children({&rssi,
                  &channel,
                  &field_rf_amp,
                  &field_lna,
                  &field_vga,
                  &field_frequency,
                  &field_volume,
                  &text_status,
                  &button_config,
                  &recent_view,
                  &detail_view});
    detail_view.hidden(true);

    button_config.on_select = [this](Button&) {
        nav_.push<AcarsSettingsView>(acars_settings_);
        nav_.set_on_pop([this]() {
            log_failed_ = false;
            refresh_ui();
        });
    };

    recent_view.on_select = [this](const AcarsRecent& entry) {
        show_detail(entry);
    };
    detail_view.on_close = [this]() {
        show_list();
    };
    detail_view.on_messages = [this]() {
        const auto& e = detail_view.entry();
        const std::string title = e.flight.empty() ? e.reg : e.reg + " " + e.flight;
        nav_.push<AcarsMessagesView>(messages_, e.key(), title,
                                     acars_settings_.small_font ? Theme::getInstance()->bg_darkest_small : Theme::getInstance()->bg_darkest);
    };

    refresh_ui();

    receiver_model.set_modulation(ReceiverModel::Mode::Capture);
    receiver_model.enable();
    audio::set_rate(audio::Rate::Hz_24000);
    audio::output::start();
}

ACARSAppView::~ACARSAppView() {
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
}

void ACARSAppView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect content{0, header_height, new_parent_rect.width(), new_parent_rect.height() - header_height};
    recent_view.set_parent_rect(content);
    detail_view.set_parent_rect(content);
}

void ACARSAppView::focus() {
    field_frequency.focus();
}

bool ACARSAppView::ensure_logger() {
    if (logger)
        return true;
    if (log_failed_)
        return false;
    auto candidate = std::make_unique<ACARSLogger>();
    if (!candidate || candidate->append(logs_dir / u"ACARS.TXT")) {
        log_failed_ = true;
        return false;
    }
    logger = std::move(candidate);
    return true;
}

// Apply the Config screen's choices: the font of the list and detail view, the status row.
void ACARSAppView::refresh_ui() {
    const auto style = acars_settings_.small_font ? Theme::getInstance()->bg_darkest_small
                                                  : Theme::getInstance()->bg_darkest;
    recent_view.set_style(style);
    detail_view.set_style(style);
    if (acars_settings_.enable_log)
        ensure_logger();
    update_status();
    set_dirty();
}

// The status row: good-CRC frame count, failed-CRC count when any, and the log indicator.
void ACARSAppView::update_status() {
    std::string s = "Msgs " + to_string_dec_uint(packet_counter);
    if (error_counter)
        s += " Err " + to_string_dec_uint(error_counter);
    if (acars_settings_.enable_log)
        s += " LOG";
    text_status.set(s);
}

void ACARSAppView::show_list() {
    detail_view.hidden(true);
    recent_view.hidden(false);
    recent_view.focus();
}

void ACARSAppView::show_detail(const AcarsRecent& entry) {
    recent_view.hidden(true);
    detail_view.hidden(false);
    detail_view.set_entry(entry);
    detail_view.focus();
}

void ACARSAppView::update_entry(const AcarsDecoded& decoded) {
    auto& entry = ::on_packet(recent_, decoded.reg);
    truncate_entries(recent_, AcarsRecent::MAX_ENTRIES);
    entry.update(decoded);
    recent_view.set_dirty();
    if (!detail_view.hidden() && detail_view.entry().key() == decoded.reg)
        detail_view.set_entry(entry);
}

void ACARSAppView::add_message(const AcarsDecoded& decoded) {
    messages_.push_front({decoded.reg, rtc_time::now(), message_head(decoded), decoded.txt, decoded.crc_ok});
    message_bytes_ += messages_.front().head.size() + decoded.txt.size();
    while (messages_.size() > MAX_MESSAGES || message_bytes_ > MAX_MESSAGE_BYTES) {
        message_bytes_ -= messages_.back().head.size() + messages_.back().text.size();
        messages_.pop_back();
    }
}

void ACARSAppView::on_packet(const ACARSPacketMessage* packet) {
    // 255 = clean CRC, 254 = FEC-repaired on M4, 253 = unfixable real frame (stats/red display).
    if (packet->state < 253)
        return;

    std::string raw{packet->message, packet->message + packet->msg_len};
    AcarsDecoded decoded = acars_decode(raw, packet->crc[0], packet->crc[1]);
    if (packet->state == 254 && decoded.crc_ok)
        decoded.fec_repaired = true;

    // Count every frame whose CRC was actually checked and failed, so the status row shows
    // reception quality even when no bad frame is attached to an aircraft below.
    if (raw.size() >= kAcarsHeaderLen && !decoded.crc_ok)
        error_counter++;

    // A frame without a registration cannot be placed in the list; drop it.
    if (decoded.reg.empty()) {
        update_status();
        return;
    }

    if (decoded.crc_ok) {
        packet_counter++;
        update_entry(decoded);
        add_message(decoded);
    } else if (!decoded.txt.empty() && ::find(recent_, decoded.reg) != recent_.end()) {
        // A bad-CRC frame never creates an aircraft (its fields are untrusted); only attach
        // it, in red, to one we already decoded cleanly.
        add_message(decoded);
    }

    update_status();

    if (acars_settings_.enable_log && ensure_logger()) {
        const char* status = decoded.crc_ok ? (decoded.fec_repaired ? "FEC" : "OK") : "BAD";
        const char* dir = decoded.from_aircraft() ? "DL" : "UL";
        const char* term = decoded.etb ? "ETB" : "ETX";
        const char* oooi = oooi_tag(decoded.label);
        std::string line = std::string(status) + " " + dir + " m=" + sanitize_field_char(decoded.mode) +
                           " ack=" + sanitize_field_char(decoded.ack) +
                           " blk=" + sanitize_field_char(decoded.block_id) + " " + term +
                           " f=" + to_string_dec_uint(receiver_model.target_frequency()) +
                           " " + decoded.reg + " " + trim_pad(decoded.flight_id) +
                           " " + decoded.label;
        if (oooi[0] != '\0') {
            line += "(";
            line += oooi;
            line += ")";
        }
        line += " " + trim_pad(decoded.msg_num) + " " + decoded.txt;
        logger->log_str(line);
    }
}

}  // namespace ui::external_app::acars_rx

namespace ui {

template <>
void RecentEntriesTable<external_app::acars_rx::AcarsRecents>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    const std::string fields[] = {
        entry.reg,
        entry.flight,
        to_string_dec_uint(entry.count),
    };
    // Each field where the header put its column: the header steps (width + 1) * 8 pixels
    // whatever the font, so with the small font the fields must not just follow each other.
    painter.fill_rectangle(target_rect, style.background);
    Coord x = target_rect.left();
    for (size_t i = 0; i < columns.size() && i < 3; i++) {
        const size_t width = columns.at(i).second;
        const Coord end = width ? x + (Coord)(width * 8) : target_rect.right();
        const size_t chars = (end - x) / style.font.char_width();
        painter.draw_string({x, target_rect.top()}, style, fields[i].substr(0, chars));
        x += (Coord)(width * 8 + 8);
    }
}

}  // namespace ui