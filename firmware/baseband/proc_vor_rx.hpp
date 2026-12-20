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

#ifndef __PROC_VOR_RX_H__
#define __PROC_VOR_RX_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"

#include "dsp_decimate.hpp"
#include "dsp_demodulate.hpp"
#include "dsp_iir.hpp"
#include "audio_compressor.hpp"

#include "audio_output.hpp"
#include "spectrum_collector.hpp"

#include <array>
#include <cstdint>
#include <cmath>

// Standalone VOR receiver baseband.
// Demodulates the AM channel at 48 kHz (so the 9960 Hz subcarrier stays
// representable) and decodes the 30 Hz reference vs. variable phase to derive
// the radial.
class VorRx : public BasebandProcessor {
   public:
    VorRx();

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t baseband_fs = 3072000;
    // VOR keeps the channel at 48 kHz instead of the AM audio 12 kHz, so the
    // 9960 Hz subcarrier stays below Nyquist. The standard AM decim_2 stage is
    // therefore omitted (its ~4.5 kHz low-pass would remove the subcarrier).
    static constexpr size_t channel_filter_decimation_factor = 1;

    std::array<complex16_t, 512> dst{};
    const buffer_c16_t dst_buffer{
        dst.data(),
        dst.size()};
    std::array<float, 32> audio{};
    const buffer_f32_t audio_buffer{
        audio.data(),
        audio.size()};

    dsp::decimate::FIRC8xR16x24FS4Decim8 decim_0{};
    dsp::decimate::FIRC16xR16x32Decim8 decim_1{};
    dsp::decimate::FIRAndDecimateComplex channel_filter{};
    int32_t channel_filter_low_f = 0;
    int32_t channel_filter_high_f = 0;
    int32_t channel_filter_transition = 0;
    bool configured{false};
    bool vor_enabled{false};

    static constexpr float vor_reference_hz{30.0f};
    static constexpr float vor_subcarrier_hz{9960.0f};
    static constexpr float vor_sample_rate_hz{48000.0f};
    // 100 ms at 48 kHz (exact integer cycles: 3x30, 9x90, 15x150, 40x400, 130x1300, 300x3000 Hz)
    static constexpr uint32_t vor_window_samples{4800};
    // 10 ms at 48 kHz for 1020 Hz Morse ident Goertzel envelope tracking
    static constexpr uint32_t morse_block_samples{480};
    // Fixed phase lag the receive chain adds to the recovered 30 Hz reference
    // tone, expressed in degrees at 30 Hz. With the 2nd-order Butterworth
    // 950 Hz subcarrier LPF (~2.56 deg group delay at 30 Hz) plus the ~0.11 deg
    // half-sample FM differentiator delay, total lag is ~2.67 deg.
    // Verified via TX->RX loopback test.
    static constexpr float vor_ref_phase_lag_deg{2.67f};
    // scipy.signal.butter(2, 950 / 24000.0, 'lowpass', analog=False)
    // Flat passband across +/-510 Hz Carson BW (-0.35 dB at 510 Hz) with crisp
    // stopband rejection of adjacent voice / 1020 Hz ident tones.
    static constexpr iir_biquad_config_t vor_sub_lpf_950hz_config{
        {0.0035497141f, 0.0070994283f, 0.0035497141f},
        {1.0f, -1.8245339741f, 0.8387328307f}};

    struct PhaseOscillator {
        float sin_v{0.0f};
        float cos_v{1.0f};
        float step_sin{0.0f};
        float step_cos{1.0f};

        void configure(float frequency_hz, float sample_rate_hz);
        float cosine() const { return cos_v; }
        float sine() const { return sin_v; }
        void advance();
        void renormalize();
    } vor_reference_osc{}, vor_subcarrier_osc{}, morse_hann_osc{};

    struct Goertzel {
        float coeff{0.0f};
        float s1{0.0f};
        float s2{0.0f};

        void configure(float frequency_hz, float sample_rate_hz);
        void reset();
        void feed(float sample);
        float magnitude() const;
    };

    // 30 Hz DFT accumulators for the variable (AM) and reference (FM) tones.
    float vor_ref_i{0.0f};
    float vor_ref_q{0.0f};
    float vor_var_i{0.0f};
    float vor_var_q{0.0f};
    // 90 Hz and 150 Hz DFT accumulators for ILS Localizer / Glide Slope DDM.
    float ils_90_i{0.0f};
    float ils_90_q{0.0f};
    float ils_150_i{0.0f};
    float ils_150_q{0.0f};
    float vor_dc_sum{0.0f};
    // Marker beacon Goertzel detectors (400 / 1300 / 3000 Hz).
    Goertzel marker_400{};
    Goertzel marker_1300{};
    Goertzel marker_3000{};
    // 1020 Hz Hann-windowed Goertzel Morse ident decoder state.
    Goertzel morse_1020{};
    float morse_dc_sum{0.0f};
    float morse_noise_floor{0.005f};
    float morse_dot_blocks{17.0f};  // ~7 WPM default (171 ms @ 10 ms/block)
    uint32_t morse_sample_count{0};
    uint16_t morse_on_blocks{0};
    uint16_t morse_off_blocks{0};
    uint8_t morse_pending_count{0};
    uint8_t morse_tree_idx{1};
    uint8_t morse_build_len{0};
    bool morse_key_down{false};
    char morse_build_buf[8]{};
    char morse_decoded_ident[8]{};
    // Subcarrier quadrature down-converter / 2nd-order Butterworth LPF / FM demod.
    IIRBiquadFilter vor_sub_lpf_i{vor_sub_lpf_950hz_config};
    IIRBiquadFilter vor_sub_lpf_q{vor_sub_lpf_950hz_config};
    float vor_sub_prev_i{0.0f};
    float vor_sub_prev_q{0.0f};
    uint32_t vor_sample_count{0};

    dsp::demodulate::AM demod_am{};
    // Two cascaded 2nd-order Butterworth low-passes (4th-order total) that strip
    // the 9960 Hz FM subcarrier out of the audio before it reaches the speaker.
    // The channel is kept wide (48 kHz) so the subcarrier survives for the
    // radial decode, so it must be filtered out of the audible path here.
    IIRBiquadFilter audio_lpf_1{};
    IIRBiquadFilter audio_lpf_2{};
    FeedForwardCompressor audio_compressor{};
    AudioOutput audio_output{};

    SpectrumCollector channel_spectrum{};

    /* NB: Threads should be the last members in the class definition. */
#ifdef PRALINE
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive,
                                   /*auto_start*/ false};
    RSSIThread rssi_thread{/*auto_start*/ false};
#else
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive};
    RSSIThread rssi_thread{};
#endif

    void configure(const AMConfigureMessage& message);
    void configure_vor(const VorRxConfigureMessage& message);
    void process_vor_metrics(const buffer_f32_t& audio);
    void process_morse_block();
    void reset_morse();
    void send_vor_status(uint16_t phase_deg, uint16_t radial_deg, uint16_t ref_level, uint16_t var_level, uint8_t quality, bool valid, bool to_from, int16_t ddm_milli, uint8_t signal_mode, const char* ident_str);
    static uint16_t normalize_degrees(float degrees);
};

#endif /*__PROC_VOR_RX_H__*/
