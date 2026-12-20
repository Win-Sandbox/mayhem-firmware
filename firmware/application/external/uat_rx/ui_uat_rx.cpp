/*
 * Copyright (C) 2026 PortaPack Mayhem contributors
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

#include "ui_uat_rx.hpp"

#include "baseband_api.hpp"
#include "file_path.hpp"
#include "portapack.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::uat_rx {

namespace {

uint32_t rtc_seconds() {
    const auto now = rtc_time::now();
    return static_cast<uint32_t>(now.hour()) * 3600u +
           static_cast<uint32_t>(now.minute()) * 60u +
           static_cast<uint32_t>(now.second());
}

std::string format_coord_e5(int32_t e5) {
    const bool neg = (e5 < 0);
    const uint32_t mag = static_cast<uint32_t>(neg ? -e5 : e5);
    const uint32_t deg = mag / 100000u;
    const uint32_t frac = mag % 100000u;
    return (neg ? "-" : "") + to_string_dec_uint(deg) + "." + to_string_dec_uint(frac, 5, '0');
}

}  // namespace

UATDetailView::UATDetailView() {
    add_children({&button_back});
    button_back.on_select = [this](Button&) {
        if (on_close) on_close();
    };
}

void UATDetailView::set_entry(const UATEntry& entry) {
    entry_ = entry;
    set_dirty();
}

void UATDetailView::focus() {
    button_back.focus();
}

void UATDetailView::paint(Painter& painter) {
    View::paint(painter);
    const auto s = style();
    const auto r = screen_rect();
    const size_t cols = r.width() / s.font.char_width();
    const Dim lh = s.font.line_height();
    Coord y = r.top();
    auto line = [&](const std::string& text) {
        if (y + lh <= r.bottom()) {
            painter.draw_string({r.left(), y}, s, text.substr(0, cols));
            y += lh;
        }
    };

    if (entry_.is_uplink) {
        const auto& u = entry_.uplink;
        line("UPLINK Slot:" + to_string_dec_uint(u.slot_id) +
             " Site:" + to_string_dec_uint(u.tisb_site_id));
        if (u.has_position) {
            line("Lat " + format_coord_e5(u.lat_e5));
            line("Lon " + format_coord_e5(u.lon_e5));
        }
        line("Hits:" + to_string_dec_uint(entry_.hits) +
             " RS:" + to_string_dec_uint(entry_.rs_errors) +
             " CFO:" + to_string_dec_int(entry_.freq_offset_hz) + "Hz");
        if (u.has_fisb) {
            line("FIS-B " + std::string(u.product_name) +
                 " (ID " + to_string_dec_uint(u.product_id) + ")");
            const std::string txt{u.text};
            for (size_t pos = 0; pos < txt.size() && y + lh < r.top() + button_back.parent_rect().top(); pos += cols) {
                line(txt.substr(pos, cols));
            }
        }
        return;
    }

    const auto& a = entry_.adsb;
    line("ICAO " + to_string_hex(a.icao, 6) + " T" + to_string_dec_uint(a.payload_type) +
         " " + uat::frame::addr_qual_name(a.addr_qual));
    if (a.has_mode_status) {
        line(std::string(a.is_callsign ? "CS " : "SQ ") +
             (a.callsign[0] ? std::string(a.callsign) : std::string("---")) +
             " " + uat::frame::emitter_cat_name(a.emitter_cat));
    }
    if (a.has_position) {
        line("Lat " + format_coord_e5(a.lat_e5));
        line("Lon " + format_coord_e5(a.lon_e5));
    }
    if (a.has_altitude) {
        line("Alt " + to_string_dec_int(a.altitude_ft) + " ft" + (a.alt_is_geo ? " GEO" : " BARO"));
    }
    if (a.has_velocity) {
        line("Spd " + to_string_dec_uint(a.ground_speed_kt) + "kt Trk " +
             to_string_dec_uint(a.track_deg) + "deg");
    }
    if (a.has_vrate) {
        line("VR  " + to_string_dec_int(a.vrate_fpm) + " fpm" + (a.vrate_is_geo ? " GEO" : " BARO"));
    }
    if (a.has_mode_status) {
        line("Emg:" + std::string(uat::frame::emergency_name(a.emergency)) +
             " SIL:" + to_string_dec_uint(a.sil) +
             " NAC:" + to_string_dec_uint(a.nacp));
    }
    line("Hits:" + to_string_dec_uint(entry_.hits) +
         " RS:" + to_string_dec_uint(entry_.rs_errors) +
         " CFO:" + to_string_dec_int(entry_.freq_offset_hz));
}

UATRxView::UATRxView(NavigationView& nav)
    : nav_{nav} {
    (void)nav_;
    baseband::run_image(portapack::spi_flash::image_tag_uat_rx);

    add_children({&label_freq, &field_rf_amp, &field_lna, &field_vga, &rssi,
                  &text_status, &button_log, &recent_view, &detail_view});
    detail_view.hidden(true);

    button_log.on_select = [this](Button&) {
        logging_ = !logging_;
        if (logging_ && !log_opened_) {
            if (!log_file_.append(logs_dir / u"UAT978.TXT")) {
                log_opened_ = true;
            }
        }
        button_log.set_text(logging_ ? "Log ON" : "Log OFF");
        refresh_status();
    };

    recent_view.on_select = [this](const UATEntry& entry) {
        show_detail(entry);
    };
    detail_view.on_close = [this]() {
        show_list();
    };

    refresh_status();
    receiver_model.enable();
}

UATRxView::~UATRxView() {
    receiver_model.disable();
    baseband::shutdown();
}

void UATRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect content{0, header_height, new_parent_rect.width(), new_parent_rect.height() - header_height};
    recent_view.set_parent_rect(content);
    detail_view.set_parent_rect(content);
}

void UATRxView::focus() {
    field_lna.focus();
}

void UATRxView::refresh_status() {
    text_status.set("Frames " + to_string_dec_uint(frames_) + (logging_ ? " LOG" : ""));
}

void UATRxView::show_list() {
    detail_view.hidden(true);
    recent_view.hidden(false);
    recent_view.focus();
}

void UATRxView::show_detail(const UATEntry& entry) {
    recent_view.hidden(true);
    detail_view.hidden(false);
    detail_view.set_entry(entry);
    detail_view.focus();
}

void UATRxView::on_frame(const UatFrameMessage& message) {
    const uint32_t now_s = rtc_seconds();

    if (message.is_uplink != 0) {
        uat::frame::UplinkInfo info{};
        if (!uat::frame::parse_uplink(message.data, message.length, info)) {
            return;
        }
        const UATEntry::Key key = UATEntry::UPLINK_FLAG |
                                  (static_cast<uint32_t>(info.tisb_site_id) << 8) |
                                  static_cast<uint32_t>(info.slot_id);
        auto& entry = ::on_packet(recent_, key);
        truncate_entries(recent_, UATEntry::MAX_ENTRIES);
        entry.is_uplink = true;
        entry.uplink = info;
        entry.hits++;
        entry.last_seen_sec = now_s;
        entry.rssi = message.rssi;
        entry.freq_offset_hz = message.freq_offset_hz;
        entry.rs_errors = message.rs_errors;

        frames_++;
        refresh_status();
        recent_view.set_dirty();
        if (!detail_view.hidden() && detail_view.entry().key() == key) {
            detail_view.set_entry(entry);
        }

        if (logging_ && log_opened_) {
            log_file_.write_entry(
                "UPLINK slot=" + to_string_dec_uint(info.slot_id) +
                " site=" + to_string_dec_uint(info.tisb_site_id) +
                " lat=" + format_coord_e5(info.lat_e5) +
                " lon=" + format_coord_e5(info.lon_e5) +
                (info.has_fisb ? (" FISB=" + std::string(info.product_name) + " " + std::string(info.text)) : ""));
        }
        return;
    }

    uat::frame::AdsbInfo info{};
    if (!uat::frame::parse_adsb(message.data, message.length, info)) {
        return;
    }
    const UATEntry::Key key = info.icao & 0xFFFFFFu;
    auto& entry = ::on_packet(recent_, key);
    truncate_entries(recent_, UATEntry::MAX_ENTRIES);
    entry.is_uplink = false;
    // Preserve previously received callsign/mode-status on basic state-vector updates.
    if (!info.has_mode_status && entry.adsb.has_mode_status) {
        info.has_mode_status = true;
        info.is_callsign = entry.adsb.is_callsign;
        info.emitter_cat = entry.adsb.emitter_cat;
        info.emergency = entry.adsb.emergency;
        info.uat_version = entry.adsb.uat_version;
        info.sil = entry.adsb.sil;
        info.nacp = entry.adsb.nacp;
        std::memcpy(info.callsign, entry.adsb.callsign, sizeof(info.callsign));
    }
    entry.adsb = info;
    entry.hits++;
    entry.last_seen_sec = now_s;
    entry.rssi = message.rssi;
    entry.freq_offset_hz = message.freq_offset_hz;
    entry.rs_errors = message.rs_errors;

    frames_++;
    refresh_status();
    recent_view.set_dirty();
    if (!detail_view.hidden() && detail_view.entry().key() == key) {
        detail_view.set_entry(entry);
    }

    if (logging_ && log_opened_) {
        log_file_.write_entry(
            "ADSB " + to_string_hex(info.icao, 6) +
            " cs=" + (info.callsign[0] ? std::string(info.callsign) : std::string("-")) +
            " lat=" + format_coord_e5(info.lat_e5) +
            " lon=" + format_coord_e5(info.lon_e5) +
            " alt=" + to_string_dec_int(info.altitude_ft) +
            " gs=" + to_string_dec_uint(info.ground_speed_kt));
    }
}

}  // namespace ui::external_app::uat_rx

namespace ui {

template <>
void RecentEntriesTable<external_app::uat_rx::UATEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns& columns) {
    std::string id_str;
    std::string alt_str;
    std::string spd_str;
    if (entry.is_uplink) {
        id_str = entry.uplink.has_fisb ? std::string(entry.uplink.product_name) : "UPLINK";
        alt_str = "S" + to_string_dec_uint(entry.uplink.slot_id);
        spd_str = "GND";
    } else {
        id_str = (entry.adsb.has_mode_status && entry.adsb.callsign[0] != '\0')
                     ? std::string(entry.adsb.callsign)
                     : to_string_hex(entry.adsb.icao, 6);
        alt_str = entry.adsb.has_altitude ? to_string_dec_int(entry.adsb.altitude_ft) : "-";
        spd_str = entry.adsb.has_velocity ? to_string_dec_uint(entry.adsb.ground_speed_kt) : "-";
    }
    const std::string fields[4] = {
        id_str,
        alt_str,
        spd_str,
        to_string_dec_uint(entry.hits),
    };
    painter.fill_rectangle(target_rect, style.background);
    Coord x = target_rect.left();
    for (size_t i = 0; i < columns.size() && i < 4; ++i) {
        const size_t width = columns.at(i).second;
        const Coord end = width ? x + static_cast<Coord>(width * 8) : target_rect.right();
        const size_t chars = static_cast<size_t>((end - x) / style.font.char_width());
        painter.draw_string({x, target_rect.top()}, style, fields[i].substr(0, chars));
        x += static_cast<Coord>(width * 8 + 8);
    }
}

}  // namespace ui
