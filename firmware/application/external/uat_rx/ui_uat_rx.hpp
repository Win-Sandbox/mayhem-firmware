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

#ifndef __UI_UAT_RX_H__
#define __UI_UAT_RX_H__

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_rssi.hpp"
#include "radio_state.hpp"
#include "recent_entries.hpp"
#include "log_file.hpp"
#include "message.hpp"
#include "rtc_time.hpp"

#include "uat_frame.hpp"

namespace ui::external_app::uat_rx {

struct UATEntry {
    using Key = uint32_t;
    static constexpr Key invalid_key = 0xFFFFFFFFu;
    static constexpr Key UPLINK_FLAG = 0x1000000u;
    static constexpr size_t MAX_ENTRIES = 16;

    Key key_id{0};
    bool is_uplink{false};
    uint32_t hits{0};
    uint32_t last_seen_sec{0};
    uint16_t rssi{0};
    int16_t freq_offset_hz{0};
    uint8_t rs_errors{0};

    uat::frame::AdsbInfo adsb{};
    uat::frame::UplinkInfo uplink{};

    UATEntry() = default;
    explicit UATEntry(const Key key)
        : key_id{key} {}

    Key key() const { return key_id; }
    uint32_t address() const { return key_id & 0xFFFFFFu; }
};

using UATEntries = RecentEntries<UATEntry>;
using UATEntriesView = RecentEntriesView<UATEntries>;

class UATDetailView : public View {
   public:
    std::function<void(void)> on_close{};

    UATDetailView();

    void set_entry(const UATEntry& entry);
    const UATEntry& entry() const { return entry_; }

    void focus() override;
    void paint(Painter& painter) override;

   private:
    UATEntry entry_{};

    Button button_back{
        {UI_POS_X_CENTER(10), UI_POS_Y_BOTTOM(4), UI_POS_WIDTH(10), UI_POS_HEIGHT(2)},
        "Back"};
};

class UATRxView : public View {
   public:
    UATRxView(NavigationView& nav);
    ~UATRxView();

    void set_parent_rect(const Rect new_parent_rect) override;
    void focus() override;

    std::string title() const override { return "UAT 978 RX"; };

   private:
    static constexpr Dim header_height = 2 * 16;
    static constexpr uint32_t uat_freq_hz = 978000000u;
    static constexpr uint32_t uat_sample_rate = 2083333u;

    NavigationView& nav_;
    RxRadioState radio_state_{
        uat_freq_hz,
        1750000,
        uat_sample_rate,
        ReceiverModel::Mode::Capture};

    LogFile log_file_{};
    bool logging_{false};
    bool log_opened_{false};
    uint32_t frames_{0};
    UATEntries recent_{};

    Text label_freq{
        {UI_POS_X(0), UI_POS_Y(0), UI_POS_WIDTH(11), UI_POS_HEIGHT(1)},
        "978.000 MHz"};
    RFAmpField field_rf_amp{
        {UI_POS_X(12), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(14), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(17), UI_POS_Y(0)}};
    RSSI rssi{
        {UI_POS_X(20), 0, UI_POS_WIDTH_REMAINING(20), 8}};

    Text text_status{
        {UI_POS_X(0), UI_POS_Y(1), UI_POS_WIDTH_REMAINING(8), UI_POS_HEIGHT(1)},
        "Frames 0"};
    Button button_log{
        {UI_POS_X_RIGHT(8), UI_POS_Y(1), UI_POS_WIDTH(8), UI_POS_HEIGHT(1)},
        "Log OFF"};

    RecentEntriesColumns columns{{
        {"ID/CS", 8},
        {"Alt", 6},
        {"Spd", 4},
        {"#", 0},
    }};
    UATEntriesView recent_view{columns, recent_};
    UATDetailView detail_view{};

    void on_frame(const UatFrameMessage& message);
    void refresh_status();
    void show_list();
    void show_detail(const UATEntry& entry);

    MessageHandlerRegistration message_handler_frame{
        Message::ID::UatFrame,
        [this](Message* const p) {
            this->on_frame(*static_cast<const UatFrameMessage*>(p));
        }};
};

}  // namespace ui::external_app::uat_rx

#endif /*__UI_UAT_RX_H__*/
