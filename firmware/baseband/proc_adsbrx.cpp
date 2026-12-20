/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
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

// https://www.icao.int/SAM/Documents/2015-SEMAUTOM/Ses4%20Presentation%20CUBA_ADSB.pdf

#include "proc_adsbrx.hpp"
#include "portapack_shared_memory.hpp"
#include "sine_table_int8.hpp"
#include "event_m4.hpp"
#include "audio_dma.hpp"

#include <cstdint>
#include <cstddef>

#include <cstring>

using namespace adsb;

bool ADSBRXProcessor::is_valid_df(uint8_t df) {
    switch (df) {
        case 0:   // Short air-air surveillance (ACAS)
        case 4:   // Surveillance, altitude reply
        case 5:   // Surveillance, identity reply
        case 11:  // All-call reply
        case 16:  // Long air-air surveillance (ACAS)
        case 17:  // Extended squitter (ADS-B)
        case 18:  // Extended squitter / non-transponder (TIS-B / ADS-R)
        case 20:  // Comm-B, altitude reply
        case 21:  // Comm-B, identity reply
            return true;
        default:
            return false;
    }
}

void ADSBRXProcessor::process_completed_frame() {
    const uint8_t df = frame.get_DF();
    const uint32_t out_amp = amp << 6;  // Scale linear peak sum to UI Amp display range

    if (df == 17U || df == 18U) {
        const uint32_t crc = frame.check_CRC();
        if (crc == 0U) {
            const ADSBFrameMessage message(frame, out_amp, 0);
            shared_memory.application_queue.push(message);
        } else if (frame.fix_single_bit_errors() && (frame.get_DF() == 17U || frame.get_DF() == 18U)) {
            const ADSBFrameMessage message(frame, out_amp, 1);
            shared_memory.application_queue.push(message);
        }
    } else if (df == 11U) {
        const uint32_t crc = frame.check_CRC();
        // Lower 7 bits carry II/SI interrogator ID; upper 17 bits must be zero.
        if (crc == 0U || (crc & 0xFFFF80U) == 0U) {
            const ADSBFrameMessage message(frame, out_amp, 0);
            shared_memory.application_queue.push(message);
        }
    } else {
        // DF 0, 4, 5, 16, 20, 21 have CRC XORed with ICAO address.
        // Require stronger SNR and clean Manchester transitions to avoid flooding the queue.
        const uint32_t nf = noise_q8 >> 8;
        const uint8_t max_weak = (msg_len == 112U) ? 12U : 6U;
        if (amp > (nf * 10U) + 32U && weak_bits <= max_weak) {
            const ADSBFrameMessage message(frame, out_amp, 0);
            shared_memory.application_queue.push(message);
        }
    }
}

void ADSBRXProcessor::execute(const buffer_c8_t& buffer) {
    // Called at 2M/2048 = 977 Hz.
    // Each sample is 500 ns. One bit is 2 samples == 1 us.
    // Bit value is the Manchester transition: lo->hi == 0, hi->lo == 1.

    if (!configured) return;

    for (size_t i = 0; i < buffer.count; i++) {
        const int32_t re = buffer.p[i].real();
        const int32_t im = buffer.p[i].imag();

        // Slow fixed-point DC offset removal (tau = 1024 samples = 512 us)
        dc_re_q10 += re - (dc_re_q10 >> 10);
        dc_im_q10 += im - (dc_im_q10 >> 10);
        const int32_t re_ac = re - (dc_re_q10 >> 10);
        const int32_t im_ac = im - (dc_im_q10 >> 10);

        // Fast linear magnitude approximation: max + (3/8)*min
        const uint32_t abs_re = static_cast<uint32_t>(re_ac < 0 ? -re_ac : re_ac);
        const uint32_t abs_im = static_cast<uint32_t>(im_ac < 0 ? -im_ac : im_ac);
        const uint32_t mx = (abs_re > abs_im) ? abs_re : abs_im;
        const uint32_t mn = (abs_re > abs_im) ? abs_im : abs_re;
        const uint32_t mag = mx + ((mn * 3U) >> 3);

        // Pulse-resistant adaptive noise floor EMA (clamped so strong bursts don't bias it)
        const uint32_t nf = noise_q8 >> 8;
        const uint32_t nf_cap = (nf * 2U) + 4U;
        const uint32_t nf_sample = (mag < nf_cap) ? mag : nf_cap;
        noise_q8 = noise_q8 + nf_sample - nf;

        if (decoding) {
            // 1 bit == 2 samples, transition between first and second half defines bit value.
            if ((sample_count & 1U) == 1U) {
                const int32_t diff = static_cast<int32_t>(prev_mag) - static_cast<int32_t>(mag);
                const uint32_t adiff = static_cast<uint32_t>(diff < 0 ? -diff : diff);
                const uint8_t bit = (diff > 0) ? 1U : 0U;

                // Track weak/ambiguous transitions relative to preamble peak mean (amp/4)/8 = amp/32
                if (adiff <= (amp >> 5)) {
                    if (weak_bits < 255U)
                        weak_bits++;
                }

                byte = static_cast<uint8_t>((byte << 1) | bit);
                bit_count++;

                if ((bit_count & 0x7U) == 0U) {
                    frame.push_byte(byte);

                    if (bit_count == 8U) {
                        const uint8_t df = byte >> 3;
                        if (!is_valid_df(df)) {
                            decoding = false;
                        } else {
                            msg_len = (df >= 16U) ? 112U : 56U;
                        }
                    } else if (bit_count == msg_len) {
                        decoding = false;
                        process_completed_frame();
                    }
                }
            }

            sample_count++;
        }

        // Store latest sample in circular preamble window (zero shifting overhead).
        win[win_idx] = mag;
        const uint32_t s0 = win[(win_idx - 16U) & window_mask];
        const uint32_t s1 = win[(win_idx - 15U) & window_mask];
        const uint32_t s2 = win[(win_idx - 14U) & window_mask];
        const uint32_t s3 = win[(win_idx - 13U) & window_mask];
        const uint32_t s4 = win[(win_idx - 12U) & window_mask];
        const uint32_t s5 = win[(win_idx - 11U) & window_mask];
        const uint32_t s6 = win[(win_idx - 10U) & window_mask];
        const uint32_t s7 = win[(win_idx - 9U) & window_mask];
        const uint32_t s8 = win[(win_idx - 8U) & window_mask];
        const uint32_t s9 = win[(win_idx - 7U) & window_mask];
        const uint32_t s10 = win[(win_idx - 6U) & window_mask];
        const uint32_t s11 = win[(win_idx - 5U) & window_mask];
        const uint32_t s12 = win[(win_idx - 4U) & window_mask];
        const uint32_t s13 = win[(win_idx - 3U) & window_mask];
        const uint32_t s14 = win[(win_idx - 2U) & window_mask];
        const uint32_t s15 = win[(win_idx - 1U) & window_mask];
        win_idx = static_cast<uint8_t>((win_idx + 1U) & window_mask);

        // Preamble shape check (peaks at indices 1, 3, 8, 10; valleys between and after).
        if (s1 > s0 && s1 > s2 &&
            s3 > s2 && s3 > s4 &&
            s8 > s7 && s8 > s9 &&
            s10 > s9 && s10 > s11) {
            const uint32_t this_amp = s1 + s3 + s8 + s10;
            // Require peak mean significantly above noise floor (~2*nf + 6 => sum > 8*nf + 24)
            if (this_amp > (nf * 8U) + 24U) {
                // Interior quiet slots < 3/8 of peak mean (3/32 of sum).
                // Edge-adjacent quiet slots < 5/8 of peak mean (5/32 of sum) to tolerate +/-0.5 sample jitter.
                const uint32_t quiet_thr = (this_amp * 3U) >> 5;
                const uint32_t edge_thr = (this_amp * 5U) >> 5;
                if (s5 < quiet_thr && s6 < quiet_thr &&
                    s12 < quiet_thr && s13 < quiet_thr &&
                    s14 < quiet_thr && s15 < quiet_thr &&
                    s4 < edge_thr && s7 < edge_thr && s11 < edge_thr) {
                    // Only preempt an active decode if the new preamble is >25% stronger.
                    if (!decoding || (this_amp > amp + (amp >> 2))) {
                        decoding = true;
                        amp = this_amp;
                        sample_count = 0;
                        bit_count = 0;
                        byte = 0;
                        weak_bits = 0;
                        msg_len = 112U;
                        frame.clear();
                    }
                }
            }
        }

        prev_mag = mag;
    }
}

void ADSBRXProcessor::on_message(const Message* const message) {
    switch (message->id) {
        case Message::ID::ADSBConfigure:
            bit_count = 0;
            sample_count = 0;
            byte = 0;
            weak_bits = 0;
            amp = 0;
            msg_len = 112U;
            prev_mag = 0;
            dc_re_q10 = 0;
            dc_im_q10 = 0;
            noise_q8 = 4U << 8;
            win_idx = 0;
            std::memset(win, 0, sizeof(win));
            decoding = false;
            configured = true;
            break;

        case Message::ID::AudioBeep:
            on_beep_message(*reinterpret_cast<const AudioBeepMessage*>(message));
            break;

        default:
            break;
    }
}

void ADSBRXProcessor::on_beep_message(const AudioBeepMessage& message) {
    audio::dma::beep_start(message.freq, message.sample_rate, message.duration_ms);
}

#ifndef _WIN32
int main() {
    audio::dma::init_audio_out();
    EventDispatcher event_dispatcher{std::make_unique<ADSBRXProcessor>()};
    event_dispatcher.run();
    return 0;
}
#endif
