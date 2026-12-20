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

#include "proc_uat_rx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstring>

UATProcessor::UATProcessor() {
    baseband_thread.start();
}

void UATProcessor::execute(const buffer_c8_t& buffer) {
    for (size_t i = 0; i < buffer.count; ++i) {
        demod_.process_sample(buffer.p[i].real(), buffer.p[i].imag());
    }
}

void UATProcessor::on_frame(
    void* context,
    const uint8_t* data,
    size_t length,
    bool is_uplink,
    uint8_t rs_errors,
    uint16_t rssi,
    int16_t freq_offset_hz) {
    auto& self = *static_cast<UATProcessor*>(context);
    auto& m = self.frame_message_;
    const size_t clamped = (length <= UatFrameMessage::MAX_LENGTH) ? length : UatFrameMessage::MAX_LENGTH;
    m.length = static_cast<uint16_t>(clamped);
    m.rssi = rssi;
    m.freq_offset_hz = freq_offset_hz;
    m.is_uplink = is_uplink ? 1u : 0u;
    m.rs_errors = rs_errors;
    std::memcpy(m.data, data, clamped);
    shared_memory.application_queue.push(m);
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<UATProcessor>()};
    event_dispatcher.run();
    return 0;
}
