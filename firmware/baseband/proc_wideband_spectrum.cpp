/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2026 gullradriel, Nilorea Studio Inc.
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

#include "proc_wideband_spectrum.hpp"
#include "audio_dma.hpp"

#include "event_m4.hpp"

#include <cstdint>
#include <cstddef>

#include <algorithm>
#include <array>

void WidebandSpectrum::execute(const buffer_c8_t& buffer) {
    // 2048 complex8_t samples per buffer.
    // 102.4us per buffer. 20480 instruction cycles per buffer.

    if (sweep_engine.active()) {
        sweep_engine.execute(buffer);
        return;
    }

    if (!configured.load(std::memory_order_acquire)) return;

    if (phase == 0) {
        spectrum_acc.fill(complex32_t{0, 0});
    }

    for (size_t i = 0; i < spectrum.size(); i++) {
        // TODO: Removed window-presum windowing, due to lack of available code RAM.
        // TODO: Apply window to improve spectrum bin sidelobes.
        const auto s0 = buffer.p[i + 0];
        const auto s1 = buffer.p[i + 1024];
        spectrum_acc[i] += complex32_t{
            static_cast<int32_t>(s0.real()) + s1.real(),
            static_cast<int32_t>(s0.imag()) + s1.imag()};
    }

    if (phase == trigger) {
        uint32_t shift = 0;
        const size_t max_frames = trigger + 1;
        while ((max_frames >> shift) > 127U) {
            ++shift;
        }
        for (size_t i = 0; i < spectrum.size(); i++) {
            const int32_t re = std::clamp<int32_t>(spectrum_acc[i].real() >> shift, -32768, 32767);
            const int32_t im = std::clamp<int32_t>(spectrum_acc[i].imag() >> shift, -32768, 32767);
            spectrum[i] = {static_cast<int16_t>(re), static_cast<int16_t>(im)};
        }
        const buffer_c16_t buffer_c16{
            spectrum.data(),
            spectrum.size(),
            buffer.sampling_rate};
        channel_spectrum.feed(
            buffer_c16,
            0, 0, 0);
        phase = 0;
    } else {
        phase++;
    }
}

void WidebandSpectrum::on_signal_message(const RequestSignalMessage& message) {
    if (message.signal == RequestSignalMessage::Signal::BeepStopRequest) {
        audio::dma::beep_stop();
    }
}

void WidebandSpectrum::on_beep_message(const AudioBeepMessage& message) {
    audio::dma::beep_start(message.freq, message.sample_rate, message.duration_ms);
}

void WidebandSpectrum::on_message(const Message* const msg) {
    switch (msg->id) {
        case Message::ID::RequestSignal:
            on_signal_message(*reinterpret_cast<const RequestSignalMessage*>(msg));
            return;

        case Message::ID::AudioBeep:
            on_beep_message(*reinterpret_cast<const AudioBeepMessage*>(msg));
            return;

        case Message::ID::SpecAnConfig:
            configured.store(false, std::memory_order_release);
            sweep_engine.configure(*reinterpret_cast<const SpecAnConfigMessage*>(msg), nullptr, baseband_thread);
            return;

        case Message::ID::UpdateSpectrum:
            if (sweep_engine.active()) {
                sweep_engine.process_pending();
                return;
            }
            channel_spectrum.on_message(msg);
            return;

        case Message::ID::SpectrumStreamingConfig:
            channel_spectrum.on_message(msg);
            return;

        case Message::ID::WidebandSpectrumConfig: {
            configured.store(false, std::memory_order_release);
            const auto& message = *reinterpret_cast<const WidebandSpectrumConfigMessage*>(msg);
            sweep_engine.stop();
            baseband_fs = message.sampling_rate;
            trigger = message.trigger;
            baseband_thread.set_sampling_rate(baseband_fs);
            phase = 0;
            configured.store(true, std::memory_order_release);
            return;
        }

        default:
            return;
    }
}

int main() {
    audio::dma::init_audio_out();  // for AudioRX app (enables audio output while this baseband image is running)
    EventDispatcher event_dispatcher{std::make_unique<WidebandSpectrum>()};
    event_dispatcher.run();
    return 0;
}
