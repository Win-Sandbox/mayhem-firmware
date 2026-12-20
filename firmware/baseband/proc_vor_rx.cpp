/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2026 PortaPack Mayhem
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

#include "proc_vor_rx.hpp"

#include "audio_output.hpp"
#include "audio_dma.hpp"
#include "dsp_fir_taps.hpp"
#include "dsp_iir_config.hpp"
#include "portapack_shared_memory.hpp"

#include "event_m4.hpp"

#include <algorithm>

namespace {
constexpr float kPi = 3.14159265358979323846f;

// Heap-indexed ITU Morse binary tree (root = 1; dit -> 2*i, dah -> 2*i + 1).
constexpr char kMorseTree[64] = {
    0, 0,
    'E', 'T',
    'I', 'A', 'N', 'M',
    'S', 'U', 'R', 'W', 'D', 'K', 'G', 'O',
    'H', 'V', 'F', 0, 'L', 0, 'P', 'J', 'B', 'X', 'C', 'Y', 'Z', 'Q', 0, 0,
    '5', '4', 0, '3', 0, 0, 0, '2',
    0, 0, 0, 0, 0, 0, 0, '1',
    '6', 0, 0, 0, 0, 0, 0, 0,
    '7', 0, 0, 0, '8', 0, '9', '0'};
}  // namespace

VorRx::VorRx() {
    channel_spectrum.set_decimation_factor(1);

    baseband_thread.start();
    rssi_thread.start();
}

void VorRx::execute(const buffer_c8_t& buffer) {
    if (!__atomic_load_n(&configured, __ATOMIC_ACQUIRE)) {
        return;
    }

    const auto decim_0_out = decim_0.execute(buffer, dst_buffer);
    const auto decim_1_out = decim_1.execute(decim_0_out, dst_buffer);

    channel_spectrum.feed(decim_1_out, channel_filter_low_f, channel_filter_high_f, channel_filter_transition);

    // No decim_2 stage: the standard AM decim_2 filter is a ~4.5 kHz low-pass
    // that would attenuate the 9960 Hz VOR subcarrier by ~60 dB and destroy the
    // reference phase. The channel stays at 48 kHz so the subcarrier survives.
    const auto channel_out = channel_filter.execute(decim_1_out, dst_buffer);

    feed_channel_stats(channel_out);

    auto audio = demod_am.execute(channel_out, audio_buffer);
    if (vor_enabled) {
        process_vor_metrics(audio);
        // Strip the 9960 Hz subcarrier from the audible signal (the metrics
        // above still ran on the unfiltered audio so the decode is unaffected).
        audio_lpf_1.execute_in_place(audio);
        audio_lpf_2.execute_in_place(audio);
    }
    audio_compressor.execute_in_place(audio);
    audio_output.write(audio);
}

void VorRx::on_message(const Message* const message) {
    switch (message->id) {
        case Message::ID::UpdateSpectrum:
        case Message::ID::SpectrumStreamingConfig:
            channel_spectrum.on_message(message);
            break;

        case Message::ID::VorRxConfigure:
            configure_vor(*reinterpret_cast<const VorRxConfigureMessage*>(message));
            break;

        case Message::ID::AMConfigure:
            configure(*reinterpret_cast<const AMConfigureMessage*>(message));
            break;

        default:
            break;
    }
}

void VorRx::configure(const AMConfigureMessage& message) {
    __atomic_store_n(&configured, false, __ATOMIC_RELEASE);
    // Always force wide symmetric 48 kHz AM taps and 48 kHz audio filters.
    // AMConfigureMessage carries 12 kHz Audio-app settings (e.g. SSB/CW taps
    // and 4x-shifted 1200 Hz HPF) that would destroy the 9960 Hz VOR subcarrier,
    // 400 Hz Marker Beacon, 1020 Hz Morse ID, and voice audio.
    decim_0.configure(taps_6k0_decim_0.taps);
    decim_1.configure(taps_6k0_decim_1.taps);
    channel_filter.configure(taps_9k0_dsb_channel.taps, channel_filter_decimation_factor);

    constexpr size_t decim_0_output_fs = baseband_fs / decim_0.decimation_factor;
    constexpr size_t decim_1_output_fs = decim_0_output_fs / decim_1.decimation_factor;
    constexpr size_t channel_filter_input_fs = decim_1_output_fs;

    channel_filter_low_f = static_cast<int32_t>(taps_9k0_dsb_channel.low_frequency_normalized * channel_filter_input_fs);
    channel_filter_high_f = static_cast<int32_t>(taps_9k0_dsb_channel.high_frequency_normalized * channel_filter_input_fs);
    channel_filter_transition = static_cast<int32_t>(taps_9k0_dsb_channel.transition_normalized * channel_filter_input_fs);

    channel_spectrum.set_decimation_factor(message.channel_spectrum_decimation_factor);
    audio_output.configure(audio_48k_hpf_300hz_config);

    __atomic_store_n(&configured, true, __ATOMIC_RELEASE);
}

void VorRx::PhaseOscillator::configure(float frequency_hz, float sample_rate_hz) {
    const float step = 2.0f * kPi * frequency_hz / sample_rate_hz;
    step_sin = sinf(step);
    step_cos = cosf(step);
    sin_v = 0.0f;
    cos_v = 1.0f;
}

void VorRx::PhaseOscillator::advance() {
    const float next_cos = (cos_v * step_cos) - (sin_v * step_sin);
    const float next_sin = (sin_v * step_cos) + (cos_v * step_sin);
    cos_v = next_cos;
    sin_v = next_sin;
}

void VorRx::PhaseOscillator::renormalize() {
    // The recursive rotator slowly drifts in amplitude over long runs;
    // rescale to the unit circle so accumulated tone levels stay meaningful.
    const float mag = sqrtf((cos_v * cos_v) + (sin_v * sin_v));
    if (mag > 0.0f) {
        const float inv = 1.0f / mag;
        cos_v *= inv;
        sin_v *= inv;
    }
}

void VorRx::Goertzel::configure(float frequency_hz, float sample_rate_hz) {
    coeff = 2.0f * cosf(2.0f * kPi * frequency_hz / sample_rate_hz);
    reset();
}

void VorRx::Goertzel::reset() {
    s1 = 0.0f;
    s2 = 0.0f;
}

void VorRx::Goertzel::feed(float sample) {
    const float s0 = sample + (coeff * s1) - s2;
    s2 = s1;
    s1 = s0;
}

float VorRx::Goertzel::magnitude() const {
    const float mag2 = (s1 * s1) + (s2 * s2) - (coeff * s1 * s2);
    return (mag2 > 0.0f) ? sqrtf(mag2) : 0.0f;
}

void VorRx::reset_morse() {
    morse_1020.configure(1020.0f, vor_sample_rate_hz);
    morse_hann_osc.configure(vor_sample_rate_hz / static_cast<float>(morse_block_samples), vor_sample_rate_hz);
    morse_dc_sum = 0.0f;
    morse_noise_floor = 0.005f;
    morse_dot_blocks = 17.0f;
    morse_sample_count = 0;
    morse_on_blocks = 0;
    morse_off_blocks = 0;
    morse_pending_count = 0;
    morse_tree_idx = 1;
    morse_build_len = 0;
    morse_key_down = false;
    morse_build_buf[0] = '\0';
    morse_decoded_ident[0] = '\0';
}

void VorRx::configure_vor(const VorRxConfigureMessage& message) {
    const bool was_configured = __atomic_exchange_n(&configured, false, __ATOMIC_ACQ_REL);
    vor_enabled = message.enabled;
    vor_reference_osc.configure(vor_reference_hz, vor_sample_rate_hz);
    vor_subcarrier_osc.configure(vor_subcarrier_hz, vor_sample_rate_hz);
    marker_400.configure(400.0f, vor_sample_rate_hz);
    marker_1300.configure(1300.0f, vor_sample_rate_hz);
    marker_3000.configure(3000.0f, vor_sample_rate_hz);
    audio_lpf_1.configure(audio_48k_lpf_3200hz_config);
    audio_lpf_2.configure(audio_48k_lpf_3200hz_config);
    vor_sub_lpf_i = IIRBiquadFilter{vor_sub_lpf_950hz_config};
    vor_sub_lpf_q = IIRBiquadFilter{vor_sub_lpf_950hz_config};
    vor_ref_i = 0.0f;
    vor_ref_q = 0.0f;
    vor_var_i = 0.0f;
    vor_var_q = 0.0f;
    ils_90_i = 0.0f;
    ils_90_q = 0.0f;
    ils_150_i = 0.0f;
    ils_150_q = 0.0f;
    vor_dc_sum = 0.0f;
    vor_sub_prev_i = 0.0f;
    vor_sub_prev_q = 0.0f;
    vor_sample_count = 0;
    reset_morse();
    if (was_configured) {
        __atomic_store_n(&configured, true, __ATOMIC_RELEASE);
    }
}

uint16_t VorRx::normalize_degrees(float degrees) {
    while (degrees < 0.0f) {
        degrees += 360.0f;
    }
    while (degrees >= 360.0f) {
        degrees -= 360.0f;
    }
    const auto rounded = static_cast<uint16_t>(degrees + 0.5f);
    return (rounded >= 360u) ? 0u : rounded;
}

void VorRx::send_vor_status(
    uint16_t phase_deg,
    uint16_t radial_deg,
    uint16_t ref_level,
    uint16_t var_level,
    uint8_t quality,
    bool valid,
    bool to_from,
    int16_t ddm_milli,
    uint8_t signal_mode,
    const char* ident_str) {
    const VorRxStatusDataMessage message{
        phase_deg, radial_deg, ref_level, var_level, quality, valid, to_from, ddm_milli, signal_mode, ident_str};
    shared_memory.application_queue.push(message);
}

void VorRx::process_morse_block() {
    const float inv_n = 1.0f / static_cast<float>(morse_block_samples);
    const float dc = morse_dc_sum * inv_n;
    // Hann window has coherent gain 0.5, so factor is 4.0 / N.
    const float amp = 4.0f * morse_1020.magnitude() * inv_n;
    const float ratio = (dc > 1e-4f) ? (amp / dc) : 0.0f;

    morse_1020.reset();
    morse_hann_osc.configure(vor_sample_rate_hz / static_cast<float>(morse_block_samples), vor_sample_rate_hz);
    morse_dc_sum = 0.0f;

    const float thresh_high = std::max(0.025f, std::min(0.06f, morse_noise_floor * 4.0f));
    const float thresh_low = thresh_high * 0.6f;
    const bool tone_active = morse_key_down ? (ratio >= thresh_low) : (ratio > thresh_high);

    if (!tone_active) {
        const float alpha = (ratio < morse_noise_floor) ? 0.05f : 0.005f;
        morse_noise_floor += alpha * (ratio - morse_noise_floor);
    }

    if (morse_key_down) {
        ++morse_on_blocks;
    } else {
        ++morse_off_blocks;
    }

    constexpr uint8_t kDebounceBlocks = 2;
    if (tone_active != morse_key_down) {
        ++morse_pending_count;
        if (morse_pending_count >= kDebounceBlocks) {
            morse_pending_count = 0;
            if (!morse_key_down) {
                // Transition OFF -> ON
                morse_key_down = true;
                morse_on_blocks = kDebounceBlocks;
                morse_off_blocks = 0;
            } else {
                // Transition ON -> OFF: classify dit/dah
                const uint16_t on_dur = (morse_on_blocks > kDebounceBlocks) ? (morse_on_blocks - kDebounceBlocks) : 0;
                morse_key_down = false;
                morse_off_blocks = kDebounceBlocks;
                morse_on_blocks = 0;
                if (on_dur >= 3 && morse_tree_idx < 32) {
                    const bool is_dah = static_cast<float>(on_dur) >= (morse_dot_blocks * 2.0f);
                    morse_tree_idx = static_cast<uint8_t>((morse_tree_idx << 1) | (is_dah ? 1u : 0u));
                    const float est_dot = is_dah ? (static_cast<float>(on_dur) / 3.0f) : static_cast<float>(on_dur);
                    morse_dot_blocks = std::clamp((0.8f * morse_dot_blocks) + (0.2f * est_dot), 8.0f, 18.0f);
                } else if (on_dur >= 3) {
                    morse_tree_idx = 63;  // overflow / invalid symbol
                }
            }
        }
    } else {
        morse_pending_count = 0;
    }

    // Flush completed character / word during key-up so ident updates promptly.
    if (!morse_key_down) {
        if (morse_tree_idx > 1 && static_cast<float>(morse_off_blocks) >= (morse_dot_blocks * 2.2f)) {
            const char ch = (morse_tree_idx < sizeof(kMorseTree)) ? kMorseTree[morse_tree_idx] : '\0';
            if (ch != '\0' && morse_build_len < (sizeof(morse_build_buf) - 1)) {
                morse_build_buf[morse_build_len++] = ch;
                morse_build_buf[morse_build_len] = '\0';
            }
            morse_tree_idx = 1;
        }
        if (morse_build_len > 0 && static_cast<float>(morse_off_blocks) >= (morse_dot_blocks * 5.5f)) {
            for (size_t k = 0; k < morse_build_len && k < sizeof(morse_decoded_ident) - 1; ++k) {
                morse_decoded_ident[k] = morse_build_buf[k];
            }
            morse_decoded_ident[std::min<size_t>(morse_build_len, sizeof(morse_decoded_ident) - 1)] = '\0';
            morse_build_len = 0;
            morse_build_buf[0] = '\0';
        }
    }
}

void VorRx::process_vor_metrics(const buffer_f32_t& audio) {
    for (size_t i = 0; i < audio.count; ++i) {
        const float sample = audio.p[i];
        const float ref_cos = vor_reference_osc.cosine();
        const float ref_sin = vor_reference_osc.sine();
        const float sub_cos = vor_subcarrier_osc.cosine();
        const float sub_sin = vor_subcarrier_osc.sine();

        // Variable signal: 30 Hz amplitude modulation of the carrier envelope.
        vor_dc_sum += sample;
        vor_var_i += sample * ref_cos;
        vor_var_q -= sample * ref_sin;

        // ILS 90 Hz (3 * 30 Hz) and 150 Hz (5 * 30 Hz) via Chebyshev identities
        // (zero extra oscillators and exact integer DFT bins over 100 ms).
        const float c2 = ref_cos * ref_cos;
        const float s2 = ref_sin * ref_sin;
        const float cos_90 = ref_cos * ((4.0f * c2) - 3.0f);
        const float sin_90 = ref_sin * (3.0f - (4.0f * s2));
        const float cos_150 = ref_cos * (5.0f + (c2 * (-20.0f + (16.0f * c2))));
        const float sin_150 = ref_sin * (5.0f + (s2 * (-20.0f + (16.0f * s2))));
        ils_90_i += sample * cos_90;
        ils_90_q -= sample * sin_90;
        ils_150_i += sample * cos_150;
        ils_150_q -= sample * sin_150;

        // Marker beacon Goertzel detectors (400 / 1300 / 3000 Hz).
        marker_400.feed(sample);
        marker_1300.feed(sample);
        marker_3000.feed(sample);

        // 1020 Hz Morse ident Hann-windowed Goertzel detector (10 ms blocks).
        const float hann = 0.5f * (1.0f - morse_hann_osc.cosine());
        morse_1020.feed(sample * hann);
        morse_dc_sum += sample;
        morse_hann_osc.advance();
        if (++morse_sample_count >= morse_block_samples) {
            morse_sample_count = 0;
            process_morse_block();
        }

        // Reference signal: 30 Hz FM on the 9960 Hz subcarrier. Quadrature
        // down-convert, 2nd-order Butterworth 950 Hz LPF, then FM-demodulate.
        const float sc_i = vor_sub_lpf_i.execute_once(sample * sub_cos);
        const float sc_q = vor_sub_lpf_q.execute_once(-sample * sub_sin);

        const float num = (sc_q * vor_sub_prev_i) - (sc_i * vor_sub_prev_q);
        const float den = (sc_i * vor_sub_prev_i) + (sc_q * vor_sub_prev_q);
        const float fm = atan2f(num, den);
        vor_sub_prev_i = sc_i;
        vor_sub_prev_q = sc_q;

        vor_ref_i += fm * ref_cos;
        vor_ref_q -= fm * ref_sin;

        vor_reference_osc.advance();
        vor_subcarrier_osc.advance();

        ++vor_sample_count;
        if (vor_sample_count < vor_window_samples) {
            continue;
        }

        const float inv_n = 1.0f / static_cast<float>(vor_window_samples);
        const float variable_phase = atan2f(vor_var_q, vor_var_i);
        const float reference_phase = atan2f(vor_ref_q, vor_ref_i);
        // Real VOR radials increase clockwise: variable tone lags reference.
        float phase_diff = ((reference_phase - variable_phase) * 180.0f / kPi) + vor_ref_phase_lag_deg;
        while (phase_diff < 0.0f) {
            phase_diff += 360.0f;
        }
        while (phase_diff >= 360.0f) {
            phase_diff -= 360.0f;
        }

        const float dc_level = vor_dc_sum * inv_n;
        const float inv_dc = (dc_level > 1e-4f) ? (1.0f / dc_level) : 0.0f;
        const float var_amp = 2.0f * sqrtf((vor_var_i * vor_var_i) + (vor_var_q * vor_var_q)) * inv_n;
        const float ref_amp = 2.0f * sqrtf((vor_ref_i * vor_ref_i) + (vor_ref_q * vor_ref_q)) * inv_n;
        const float var_ratio = var_amp * inv_dc;

        const float m_90 = 2.0f * sqrtf((ils_90_i * ils_90_i) + (ils_90_q * ils_90_q)) * inv_n * inv_dc;
        const float m_150 = 2.0f * sqrtf((ils_150_i * ils_150_i) + (ils_150_q * ils_150_q)) * inv_n * inv_dc;
        const float ddm = m_150 - m_90;
        const float ddm_scaled = std::clamp(ddm * 1000.0f, -1000.0f, 1000.0f);
        const int16_t ddm_milli = static_cast<int16_t>((ddm_scaled >= 0.0f) ? (ddm_scaled + 0.5f) : (ddm_scaled - 0.5f));

        const float m_400 = 2.0f * marker_400.magnitude() * inv_n * inv_dc;
        const float m_1300 = 2.0f * marker_1300.magnitude() * inv_n * inv_dc;
        const float m_3000 = 2.0f * marker_3000.magnitude() * inv_n * inv_dc;

        const auto phase_deg = normalize_degrees(phase_diff);
        const auto radial_deg = phase_deg;
        const auto ref_level = static_cast<uint16_t>(std::min(65535.0f, ref_amp * 10000.0f));
        const auto var_level = static_cast<uint16_t>(std::min(65535.0f, var_ratio * 1000.0f));
        // TO/FROM depends on the operator-selected OBS course in VorRxView.
        const bool to_from = false;

        NavSignalMode mode = NavSignalMode::None;
        bool valid = false;
        uint8_t quality = 0;

        const bool vor_locked = (ref_amp > 0.03f) && (var_ratio > 0.15f);
        if (vor_locked) {
            mode = NavSignalMode::VOR;
            valid = true;
            quality = static_cast<uint8_t>(std::clamp((ref_amp / 0.065f) * 100.0f, 0.0f, 100.0f));
        } else if ((m_90 + m_150) > 0.12f) {
            mode = NavSignalMode::ILS_LOC;
            valid = true;
            quality = static_cast<uint8_t>(std::clamp(((m_90 + m_150) / 0.40f) * 100.0f, 0.0f, 100.0f));
        } else {
            const float m_max = std::max(m_400, std::max(m_1300, m_3000));
            if (m_max > 0.15f) {
                if (m_400 == m_max && m_400 > 2.5f * m_1300 && m_400 > 2.5f * m_3000) {
                    mode = NavSignalMode::MarkerOuter;
                } else if (m_1300 == m_max && m_1300 > 2.5f * m_400 && m_1300 > 2.5f * m_3000) {
                    mode = NavSignalMode::MarkerMiddle;
                } else if (m_3000 == m_max && m_3000 > 2.5f * m_400 && m_3000 > 2.5f * m_1300) {
                    mode = NavSignalMode::MarkerInner;
                }
                if (mode != NavSignalMode::None) {
                    valid = true;
                    quality = static_cast<uint8_t>(std::clamp((m_max / 0.95f) * 100.0f, 0.0f, 100.0f));
                }
            }
        }

        send_vor_status(
            phase_deg, radial_deg, ref_level, var_level, quality, valid, to_from, ddm_milli, static_cast<uint8_t>(mode), morse_decoded_ident);

        vor_reference_osc.renormalize();
        vor_subcarrier_osc.renormalize();
        vor_sample_count = 0;
        vor_ref_i = 0.0f;
        vor_ref_q = 0.0f;
        vor_var_i = 0.0f;
        vor_var_q = 0.0f;
        ils_90_i = 0.0f;
        ils_90_q = 0.0f;
        ils_150_i = 0.0f;
        ils_150_q = 0.0f;
        vor_dc_sum = 0.0f;
        marker_400.reset();
        marker_1300.reset();
        marker_3000.reset();
    }
}

int main() {
    audio::dma::init_audio_out();

    EventDispatcher event_dispatcher{std::make_unique<VorRx>()};
    event_dispatcher.run();
    return 0;
}
