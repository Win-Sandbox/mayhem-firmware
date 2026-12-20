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

#ifndef __UI_SELCAL_RX_H__
#define __UI_SELCAL_RX_H__

#include "ui.hpp"
#include "ui_freq_field.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_rssi.hpp"
#include "ui_widget.hpp"
#include "log_file.hpp"
#include "message.hpp"
#include "radio_state.hpp"

#include <array>

namespace ui::external_app::selcal_rx {

struct SelcalLogEntry {
    uint8_t hour{0};
    uint8_t minute{0};
    uint8_t second{0};
    uint16_t snr_db10{0};
    char code[5]{};
};

class SelcalRxView : public View {
   public:
    SelcalRxView(NavigationView& nav);
    ~SelcalRxView();

    void focus() override;
    void paint(Painter& painter) override;

    std::string title() const override { return "SELCAL RX"; };

   private:
    static constexpr size_t kMaxHistory = 12;

    NavigationView& nav_;
    RxRadioState radio_state_{
        8906000,
        1750000,
        3072000,
        ReceiverModel::Mode::AMAudio};

    LogFile log_file_{};
    bool logging_{false};
    bool log_opened_{false};
    uint32_t decoded_count_{0};
    std::array<SelcalLogEntry, kMaxHistory> history_{};
    size_t history_count_{0};

    FrequencyField field_frequency{
        {UI_POS_X(0), UI_POS_Y(0)}};
    RFAmpField field_rf_amp{
        {UI_POS_X(11), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(13), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(16), UI_POS_Y(0)}};
    RSSI rssi{
        {UI_POS_X(19), 0, UI_POS_WIDTH_REMAINING(19), 8}};

    OptionsField options_mode{
        {UI_POS_X(0), UI_POS_Y(1)},
        3,
        {
            {"USB", 2},
            {"LSB", 3},
            {"AM ", 1},
        }};
    OptionsField options_preset{
        {UI_POS_X(4), UI_POS_Y(1)},
        8,
        {
            {"8.906 HF", 8906000},
            {"5.598 HF", 5598000},
            {"6.628 HF", 6628000},
            {"8.891 HF", 8891000},
            {"10.048HF", 10048000},
            {"11.309HF", 11309000},
            {"13.297HF", 13297000},
            {"131.55AM", 131550000},
        }};
    AudioVolumeField field_volume{
        {UI_POS_X(13), UI_POS_Y(1)}};
    Button button_log{
        {UI_POS_X_RIGHT(8), UI_POS_Y(1), UI_POS_WIDTH(8), UI_POS_HEIGHT(1)},
        "Log OFF"};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(2), UI_POS_WIDTH_REMAINING(0), UI_POS_HEIGHT(1)},
        "SELCAL Ready  Count 0"};

    void on_selcal(const SelcalCodeMessage& message);
    void apply_mode(OptionsField::value_t am_cfg_idx);

    MessageHandlerRegistration message_handler_selcal{
        Message::ID::SelcalCode,
        [this](Message* const p) {
            this->on_selcal(*static_cast<const SelcalCodeMessage*>(p));
        }};
};

}  // namespace ui::external_app::selcal_rx

#endif /*__UI_SELCAL_RX_H__*/
