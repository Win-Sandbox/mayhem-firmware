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

#include "proc_selcal_rx.hpp"

#include "audio_dma.hpp"
#include "dsp_fir_taps.hpp"
#include "dsp_iir_config.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstring>

SELCALProcessor::SELCALProcessor() {
    decim_0_.configure(taps_6k0_decim_0.taps);
    decim_1_.configure(taps_6k0_decim_1.taps);
    decim_2_.configure(taps_6k0_decim_2.taps, 4);
    channel_filter_.configure(taps_2k8_usb_channel.taps, 1);
    audio_output_.configure(audio_12k_hpf_300hz_config);
    baseband_thread.start();
    rssi_thread.start();
}

void SELCALProcessor::configure(const AMConfigureMessage& message) {
    configured_.store(false, std::memory_order_release);
    decim_0_.configure(message.decim_0_filter.taps);
    decim_1_.configure(message.decim_1_filter.taps);
    decim_2_.configure(message.decim_2_filter.taps, 4);
    channel_filter_.configure(message.channel_filter.taps, 1);
    modulation_mode_ = static_cast<int8_t>(message.modulation);
    dc_x1_ = 0.0f;
    dc_y1_ = 0.0f;
    detector_.reset();
    audio_output_.configure(message.audio_hpf_lpf_config);
    configured_.store(true, std::memory_order_release);
}

void SELCALProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::AMConfigure) {
        configure(*reinterpret_cast<const AMConfigureMessage*>(message));
    }
}

void SELCALProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured_.load(std::memory_order_acquire)) {
        return;
    }

    const auto d0 = decim_0_.execute(buffer, dst_buffer_);
    const auto d1 = decim_1_.execute(d0, ch_buffer_);
    const auto d2 = decim_2_.execute(d1, dst_buffer_);
    const auto ch = channel_filter_.execute(d2, ch_buffer_);
    feed_channel_stats(ch);

    buffer_f32_t audio = (modulation_mode_ == static_cast<int8_t>(AMConfigureMessage::Modulation::DSB))
                             ? demod_am_.execute(ch, audio_buffer_)
                             : demod_ssb_.execute(ch, audio_buffer_);

    // Remove carrier DC on AM (~10 Hz 1-pole HPF at 12 kHz; < 0.01 dB attenuation at 312.6 Hz).
    if (modulation_mode_ == static_cast<int8_t>(AMConfigureMessage::Modulation::DSB)) {
        float x1 = dc_x1_;
        float y1 = dc_y1_;
        for (size_t i = 0; i < audio.count; ++i) {
            const float x0 = audio.p[i];
            const float y0 = x0 - x1 + 0.995f * y1;
            x1 = x0;
            y1 = y0;
            audio.p[i] = y0;
        }
        dc_x1_ = x1;
        dc_y1_ = y1;
    }

    selcal::Detection det{};
    for (size_t i = 0; i < audio.count; ++i) {
        if (detector_.feed(audio.p[i], det)) {
            code_msg_.snr_db10 = det.snr_db10;
            code_msg_.valid = 1u;
            std::memcpy(code_msg_.code, det.code, sizeof(code_msg_.code));
            shared_memory.application_queue.push(code_msg_);
        }
    }

    audio_output_.write(audio);
}

int main() {
    audio::dma::init_audio_out();

    EventDispatcher event_dispatcher{std::make_unique<SELCALProcessor>()};
    event_dispatcher.run();
    return 0;
}
