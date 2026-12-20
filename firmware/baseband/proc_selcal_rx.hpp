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

#ifndef __PROC_SELCAL_RX_H__
#define __PROC_SELCAL_RX_H__

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace selcal {

// ICAO Annex 10 standard 16 SELCAL tones (letters A-S, omitting I, N, O).
static constexpr size_t kNumTones = 16;
static constexpr uint32_t kAudioSampleRate = 12000;
static constexpr size_t kBlockSamples = 1200;  // 100 ms per frame -> 10 Hz resolution

static constexpr std::array<char, kNumTones> kToneLetters{{'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H',
                                                           'J', 'K', 'L', 'M', 'P', 'Q', 'R', 'S'}};

static constexpr std::array<float, kNumTones> kToneFreqsHz{{312.6f, 346.7f, 384.6f, 426.6f, 473.2f, 524.8f, 582.1f, 645.7f,
                                                            716.1f, 794.3f, 881.0f, 977.2f, 1083.9f, 1202.3f, 1333.5f, 1479.1f}};

struct Detection {
    char code[5]{};  // e.g. "ABCD\0"
    uint16_t snr_db10{0};
};

// Real-time Hann-windowed 16-bin Goertzel SELCAL dual-tone decoder.
class SelcalDetector {
   public:
    static constexpr float kPi = 3.14159265358979323846f;
    static constexpr float kMinTonePower = 1.0f;    // Floor against digital silence
    static constexpr float kMaxTwistRatio = 10.0f;  // Max 10 dB difference between the 2 tones
    static constexpr float kMinIsolRatio = 6.31f;   // Min 8 dB above the 3rd-highest tone
    static constexpr uint8_t kMinPulseFrames = 4;   // 400 ms minimum pulse duration
    static constexpr uint8_t kMaxPulseFrames = 16;  // 1600 ms maximum pulse duration
    static constexpr uint8_t kMaxGapFrames = 6;     // 600 ms maximum gap between pulses
    static constexpr uint8_t kCooldownFrames = 2;   // Quiet frames before re-arming

    SelcalDetector() {
        const float fs = static_cast<float>(kAudioSampleRate);
        for (size_t k = 0; k < kNumTones; ++k) {
            const float w = 2.0f * kPi * kToneFreqsHz[k] / fs;
            coeffs_[k] = 2.0f * std::cos(w);
        }
        const float step = 2.0f * kPi / static_cast<float>(kBlockSamples);
        cos_step_ = std::cos(step);
        sin_step_ = std::sin(step);
        reset();
    }

    void reset() {
        sample_idx_ = 0;
        win_c_ = 1.0f;
        win_s_ = 0.0f;
        s1_.fill(0.0f);
        s2_.fill(0.0f);
        state_ = State::Idle;
        p1_lo_ = 0;
        p1_hi_ = 0;
        p2_lo_ = 0;
        p2_hi_ = 0;
        pulse_frames_ = 0;
        gap_frames_ = 0;
        cooldown_frames_ = 0;
        snr_accum_ = 0.0f;
        snr_count_ = 0;
    }

    // Feed one 12 kHz DC-removed audio sample.
    // Returns true and fills `out` when a valid 4-letter SELCAL code is decoded.
    bool feed(float sample, Detection& out) {
        const float win = 0.5f * (1.0f - win_c_);
        const float xw = sample * win;

        // Advance Hann quadrature oscillator (reset each block to prevent drift).
        const float next_c = win_c_ * cos_step_ - win_s_ * sin_step_;
        const float next_s = win_s_ * cos_step_ + win_c_ * sin_step_;
        win_c_ = next_c;
        win_s_ = next_s;

        for (size_t k = 0; k < kNumTones; ++k) {
            const float s0 = xw + coeffs_[k] * s1_[k] - s2_[k];
            s2_[k] = s1_[k];
            s1_[k] = s0;
        }

        ++sample_idx_;
        if (sample_idx_ < kBlockSamples) {
            return false;
        }

        // End of 100 ms block: evaluate powers and run state machine.
        std::array<float, kNumTones> pwr{};
        float total_pwr = 0.0f;
        size_t i0 = 0;
        size_t i1 = 1;
        size_t i2 = 2;
        float p0 = -1.0f;
        float p1 = -1.0f;
        float p2 = -1.0f;

        for (size_t k = 0; k < kNumTones; ++k) {
            const float p = s1_[k] * s1_[k] + s2_[k] * s2_[k] - coeffs_[k] * s1_[k] * s2_[k];
            const float pk = (p > 0.0f) ? p : 0.0f;
            pwr[k] = pk;
            total_pwr += pk;
            if (pk > p0) {
                p2 = p1;
                i2 = i1;
                p1 = p0;
                i1 = i0;
                p0 = pk;
                i0 = k;
            } else if (pk > p1) {
                p2 = p1;
                i2 = i1;
                p1 = pk;
                i1 = k;
            } else if (pk > p2) {
                p2 = pk;
                i2 = k;
            }
        }
        (void)i2;
        (void)pwr;

        // Reset accumulators for next 100 ms block.
        sample_idx_ = 0;
        win_c_ = 1.0f;
        win_s_ = 0.0f;
        s1_.fill(0.0f);
        s2_.fill(0.0f);

        const float noise_avg = (total_pwr - p0 - p1) / static_cast<float>(kNumTones - 2);
        const bool pair_valid = (p0 >= kMinTonePower) &&
                                (p1 > 0.0f) &&
                                (p0 <= p1 * kMaxTwistRatio) &&
                                (p1 >= p2 * kMinIsolRatio);

        uint8_t lo = 0;
        uint8_t hi = 0;
        float frame_snr_db = 0.0f;
        if (pair_valid) {
            lo = static_cast<uint8_t>((i0 < i1) ? i0 : i1);
            hi = static_cast<uint8_t>((i0 < i1) ? i1 : i0);
            const float sig_avg = 0.5f * (p0 + p1);
            const float denom = (noise_avg > 1e-6f) ? noise_avg : 1e-6f;
            const float ratio = sig_avg / denom;
            frame_snr_db = (ratio > 1.0f) ? (10.0f * std::log10(ratio)) : 0.0f;
        }

        return step_state(pair_valid, lo, hi, frame_snr_db, out);
    }

   private:
    enum class State : uint8_t {
        Idle,
        Pulse1,
        Gap,
        Pulse2,
        Cooldown,
    };

    std::array<float, kNumTones> coeffs_{};
    std::array<float, kNumTones> s1_{};
    std::array<float, kNumTones> s2_{};
    float cos_step_{1.0f};
    float sin_step_{0.0f};
    float win_c_{1.0f};
    float win_s_{0.0f};
    size_t sample_idx_{0};

    State state_{State::Idle};
    uint8_t p1_lo_{0};
    uint8_t p1_hi_{0};
    uint8_t p2_lo_{0};
    uint8_t p2_hi_{0};
    uint8_t pulse_frames_{0};
    uint8_t gap_frames_{0};
    uint8_t cooldown_frames_{0};
    float snr_accum_{0.0f};
    uint16_t snr_count_{0};

    bool disjoint_from_p1(uint8_t lo, uint8_t hi) const {
        return (lo != p1_lo_) && (lo != p1_hi_) && (hi != p1_lo_) && (hi != p1_hi_);
    }

    bool step_state(bool valid, uint8_t lo, uint8_t hi, float snr_db, Detection& out) {
        switch (state_) {
            case State::Idle:
                if (valid) {
                    p1_lo_ = lo;
                    p1_hi_ = hi;
                    pulse_frames_ = 1;
                    gap_frames_ = 0;
                    snr_accum_ = snr_db;
                    snr_count_ = 1;
                    state_ = State::Pulse1;
                }
                return false;

            case State::Pulse1:
                if (valid && lo == p1_lo_ && hi == p1_hi_) {
                    ++pulse_frames_;
                    snr_accum_ += snr_db;
                    ++snr_count_;
                    if (pulse_frames_ > kMaxPulseFrames) {
                        state_ = State::Idle;
                    }
                    return false;
                }
                if (pulse_frames_ >= kMinPulseFrames) {
                    if (valid && disjoint_from_p1(lo, hi)) {
                        p2_lo_ = lo;
                        p2_hi_ = hi;
                        pulse_frames_ = 1;
                        gap_frames_ = 0;
                        snr_accum_ += snr_db;
                        ++snr_count_;
                        state_ = State::Pulse2;
                    } else {
                        gap_frames_ = 1;
                        state_ = State::Gap;
                    }
                } else if (valid) {
                    p1_lo_ = lo;
                    p1_hi_ = hi;
                    pulse_frames_ = 1;
                    snr_accum_ = snr_db;
                    snr_count_ = 1;
                } else {
                    state_ = State::Idle;
                }
                return false;

            case State::Gap:
                if (valid) {
                    if (lo == p1_lo_ && hi == p1_hi_) {
                        if (pulse_frames_ < kMaxPulseFrames) {
                            ++pulse_frames_;
                            state_ = State::Pulse1;
                        } else {
                            state_ = State::Idle;
                        }
                    } else if (disjoint_from_p1(lo, hi)) {
                        p2_lo_ = lo;
                        p2_hi_ = hi;
                        pulse_frames_ = 1;
                        snr_accum_ += snr_db;
                        ++snr_count_;
                        state_ = State::Pulse2;
                    } else {
                        // Repeated tone across pulses violates ICAO SELCAL standard.
                        state_ = State::Idle;
                    }
                    return false;
                }
                ++gap_frames_;
                if (gap_frames_ > kMaxGapFrames) {
                    state_ = State::Idle;
                }
                return false;

            case State::Pulse2:
                if (valid && lo == p2_lo_ && hi == p2_hi_) {
                    ++pulse_frames_;
                    snr_accum_ += snr_db;
                    ++snr_count_;
                    if (pulse_frames_ >= kMinPulseFrames) {
                        out.code[0] = kToneLetters[p1_lo_];
                        out.code[1] = kToneLetters[p1_hi_];
                        out.code[2] = kToneLetters[p2_lo_];
                        out.code[3] = kToneLetters[p2_hi_];
                        out.code[4] = '\0';
                        const float avg_snr = (snr_count_ > 0) ? (snr_accum_ / static_cast<float>(snr_count_)) : 0.0f;
                        int32_t db10 = static_cast<int32_t>(avg_snr * 10.0f + 0.5f);
                        if (db10 < 0) db10 = 0;
                        if (db10 > 600) db10 = 600;
                        out.snr_db10 = static_cast<uint16_t>(db10);
                        cooldown_frames_ = 0;
                        state_ = State::Cooldown;
                        return true;
                    }
                    return false;
                }
                state_ = State::Idle;
                return false;

            case State::Cooldown:
                if (valid && lo == p2_lo_ && hi == p2_hi_) {
                    cooldown_frames_ = 0;
                } else {
                    ++cooldown_frames_;
                    if (cooldown_frames_ >= kCooldownFrames) {
                        state_ = State::Idle;
                    }
                }
                return false;
        }
        return false;
    }
};

}  // namespace selcal

#ifndef SELCAL_HOST_TEST

#include <atomic>

#include "audio_output.hpp"
#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "dsp_decimate.hpp"
#include "dsp_demodulate.hpp"
#include "message.hpp"
#include "rssi_thread.hpp"

// Aviation SELCAL (ICAO 16-tone dual-tone selective calling) decoder.
// Uses AM (DSB) or SSB (USB/LSB) demodulation at 12 kHz audio rate.
class SELCALProcessor : public BasebandProcessor {
   public:
    SELCALProcessor();

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t baseband_fs = 3072000;

    std::array<complex16_t, 512> dst_{};
    const buffer_c16_t dst_buffer_{dst_.data(), dst_.size()};
    std::array<complex16_t, 32> ch_buf_{};
    const buffer_c16_t ch_buffer_{ch_buf_.data(), ch_buf_.size()};
    std::array<float, 32> audio_buf_{};
    const buffer_f32_t audio_buffer_{audio_buf_.data(), audio_buf_.size()};

    dsp::decimate::FIRC8xR16x24FS4Decim8 decim_0_{};
    dsp::decimate::FIRC16xR16x32Decim8 decim_1_{};
    dsp::decimate::FIRAndDecimateComplex decim_2_{};
    dsp::decimate::FIRAndDecimateComplex channel_filter_{};

    dsp::demodulate::AM demod_am_{};
    dsp::demodulate::SSB demod_ssb_{};
    int8_t modulation_mode_{static_cast<int8_t>(AMConfigureMessage::Modulation::SSB)};
    float dc_x1_{0.0f};
    float dc_y1_{0.0f};

    selcal::SelcalDetector detector_{};
    SelcalCodeMessage code_msg_{};
    AudioOutput audio_output_{};
    std::atomic<bool> configured_{true};

    void configure(const AMConfigureMessage& message);

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive, false};
    RSSIThread rssi_thread{false};
};

#endif /* SELCAL_HOST_TEST */

#endif /*__PROC_SELCAL_RX_H__*/
