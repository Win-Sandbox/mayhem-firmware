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

#ifndef __PROC_UAT_RX_H__
#define __PROC_UAT_RX_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"

#include "uat_decoder.hpp"
#include "message.hpp"

// UAT 978 MHz ADS-B / TIS-B / FIS-B receiver (RTCA DO-282B).
// Sample rate 2,083,333 Hz = 2 samples/bit of 1.041667 Mbps CPFSK (+/-312.5 kHz).
class UATProcessor : public BasebandProcessor {
   public:
    UATProcessor();

    void execute(const buffer_c8_t& buffer) override;

   private:
    static constexpr uint32_t baseband_fs = 2083333;

    uat::UatDemodulator demod_{on_frame, this};
    UatFrameMessage frame_message_{};

    static void on_frame(
        void* context,
        const uint8_t* data,
        size_t length,
        bool is_uplink,
        uint8_t rs_errors,
        uint16_t rssi,
        int16_t freq_offset_hz);

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive, false};
    RSSIThread rssi_thread{};
};

#endif /*__PROC_UAT_RX_H__*/
