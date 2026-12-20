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

#include "ui_selcal_rx.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "file_path.hpp"
#include "portapack.hpp"
#include "rtc_time.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::selcal_rx {

SelcalRxView::SelcalRxView(NavigationView& nav)
    : nav_{nav} {
    (void)nav_;
    baseband::run_image(portapack::spi_flash::image_tag_selcal_rx);

    add_children({&field_frequency, &field_rf_amp, &field_lna, &field_vga, &rssi,
                  &options_mode, &options_preset, &field_volume, &button_log, &text_status});

    field_frequency.set_step(1000);
    field_frequency.set_value(receiver_model.target_frequency());
    field_frequency.on_change = [](rf::Frequency f) {
        receiver_model.set_target_frequency(f);
    };

    options_mode.on_change = [this](size_t, OptionsField::value_t v) {
        apply_mode(v);
    };

    options_preset.on_change = [this](size_t, OptionsField::value_t f) {
        receiver_model.set_target_frequency(static_cast<rf::Frequency>(f));
        field_frequency.set_value(static_cast<rf::Frequency>(f));
        // Auto-select AM for VHF airband presets, USB for HF oceanic MWARA presets.
        if (f >= 118000000) {
            options_mode.set_by_value(1);
            apply_mode(1);
        } else {
            options_mode.set_by_value(2);
            apply_mode(2);
        }
    };

    button_log.on_select = [this](Button&) {
        logging_ = !logging_;
        if (logging_ && !log_opened_) {
            if (!log_file_.append(logs_dir / u"SELCAL.TXT")) {
                log_opened_ = true;
            }
        }
        button_log.set_text(logging_ ? "Log ON" : "Log OFF");
    };

    audio::set_rate(audio::Rate::Hz_12000);
    audio::output::start();
    receiver_model.set_am_configuration(2);  // USB 2.8 kHz default for HF oceanic MWARA
    receiver_model.enable();
}

SelcalRxView::~SelcalRxView() {
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
}

void SelcalRxView::focus() {
    options_preset.focus();
}

void SelcalRxView::apply_mode(OptionsField::value_t am_cfg_idx) {
    receiver_model.set_am_configuration(static_cast<uint8_t>(am_cfg_idx));
}

void SelcalRxView::paint(Painter& painter) {
    View::paint(painter);
    const auto s = style();
    const auto r = screen_rect();
    const Coord list_top = r.top() + UI_POS_Y(3) + 4;
    const Dim lh = s.font.line_height();

    painter.fill_rectangle({r.left(), list_top, r.width(), static_cast<Dim>(r.bottom() - list_top)}, s.background);
    painter.draw_string({r.left(), list_top}, s, "TIME      CODE   SNR");

    Coord y = list_top + lh + 2;
    for (size_t i = 0; i < history_count_ && y + lh <= r.bottom(); ++i) {
        const auto& e = history_[i];
        const std::string line =
            to_string_dec_uint(e.hour, 2, '0') + ":" +
            to_string_dec_uint(e.minute, 2, '0') + ":" +
            to_string_dec_uint(e.second, 2, '0') + "  " +
            e.code[0] + e.code[1] + "-" + e.code[2] + e.code[3] + "  " +
            to_string_dec_uint(e.snr_db10 / 10u) + "." +
            to_string_dec_uint(e.snr_db10 % 10u) + "dB";
        painter.draw_string({r.left(), y}, s, line);
        y += lh;
    }
}

void SelcalRxView::on_selcal(const SelcalCodeMessage& message) {
    if (!message.valid) {
        return;
    }

    const auto now = rtc_time::now();
    SelcalLogEntry entry{};
    entry.hour = static_cast<uint8_t>(now.hour());
    entry.minute = static_cast<uint8_t>(now.minute());
    entry.second = static_cast<uint8_t>(now.second());
    entry.snr_db10 = message.snr_db10;
    std::memcpy(entry.code, message.code, sizeof(entry.code));
    entry.code[4] = '\0';

    if (history_count_ < kMaxHistory) {
        ++history_count_;
    }
    for (size_t i = history_count_ - 1; i > 0; --i) {
        history_[i] = history_[i - 1];
    }
    history_[0] = entry;

    ++decoded_count_;
    text_status.set(
        "Last: " + std::string(1, entry.code[0]) + entry.code[1] + "-" +
        entry.code[2] + entry.code[3] + "  #" + to_string_dec_uint(decoded_count_));
    set_dirty();

    if (logging_ && log_opened_) {
        log_file_.write_entry(
            std::string(1, entry.code[0]) + entry.code[1] + "-" +
            entry.code[2] + entry.code[3] +
            " f=" + to_string_dec_uint(receiver_model.target_frequency()) +
            " SNR=" + to_string_dec_uint(entry.snr_db10 / 10u) + "." +
            to_string_dec_uint(entry.snr_db10 % 10u) + "dB");
    }
}

}  // namespace ui::external_app::selcal_rx
