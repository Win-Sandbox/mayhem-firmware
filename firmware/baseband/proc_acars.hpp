/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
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

#ifndef __PROC_ACARS_H__
#define __PROC_ACARS_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "rssi_thread.hpp"

#include "dsp_decimate.hpp"

#include "message.hpp"
#include "audio_output.hpp"
#include "crc.hpp"

#include <array>
#include <complex>
#include <cstdint>
#include <cstddef>

/*
 * ACARS (ARINC 618) VHF datalink receiver.
 *
 * Signal chain:
 *   IQ 2.4576 MHz -> decimate to 38.4 kHz -> AM envelope -> DC block
 *                 -> MSK demodulator (2400 bps, 1800 Hz carrier, +/-600 Hz)
 *                 -> byte framing (SYN/SYN/SOH .. ETX/ETB + CRC).
 *
 * The MSK demodulator (coherent down-mix to baseband with a matched filter,
 * phase-differential bit decision and a carrier PLL) is adapted from acarsdec
 * by Thierry Leconte (LGPL-2). Constants are rescaled from acarsdec's 12.5 kHz
 * internal rate to the 38.4 kHz rate used here (exactly 16 samples/bit).
 */

typedef enum { WSYN,
               SYN2,
               SOH1,
               TXT,
               CRC1,
               CRC2,
               ACARS_END } Acarsstate;

class ACARSProcessor : public BasebandProcessor {
   public:
    ACARSProcessor();

    void execute(const buffer_c8_t& buffer) override;

   private:
    static constexpr size_t baseband_fs = 2457600;

    // MSK demodulator parameters (see acarsdec msk.c, rescaled to 38.4 kHz).
    static constexpr float INTRATE = 38400.0f;
    static constexpr float CARRIER_HZ = 1800.0f;      // MSK centre tone
    static constexpr float HALF_SPACING_HZ = 600.0f;  // tones at 1800 +/- 600 Hz
    static constexpr int FLEN = 33;                   // (INTRATE/1200)+1 matched-filter taps
    static constexpr float DC_ALPHA = 0.995f;         // tau ~5.2 ms @ 38.4 kHz
    static constexpr float PLL_KP = 0.25f;            // proportional phase nudge (rad)
    static constexpr float PLL_KI = 0.0012f;          // integral freq gain (rad/sample)
    static constexpr float PLL_DF_MAX_HZ = 25.0f;     // carrier offset clamp
    static constexpr float TIMING_KT = 0.35f;         // Gardner timing gain
    static constexpr int MAXPERR = 3;                 // tolerated parity errors per frame
    static constexpr uint8_t MIN_FRAME_LEN = 13;      // fixed ARINC 618 header before CRC

    struct BiquadState {
        float z1r = 0.0f;
        float z2r = 0.0f;
        float z1i = 0.0f;
        float z2i = 0.0f;
    };

    std::array<complex16_t, 512> dst{};
    const buffer_c16_t dst_buffer{
        dst.data(),
        dst.size()};

    std::array<float, 32> audio{};
    std::array<float, 20> audio_24k{};  // 38.4 kHz -> 24.0 kHz (8:5 ratio)
    int resample_phase = 0;
    float prev_audio = 0.0f;

    dsp::decimate::FIRC8xR16x24FS4Decim8 decim_0{};  // translate FS/4 + /8
    dsp::decimate::FIRC16xR16x32Decim8 decim_1{};    // /8  -> 38.4 kHz
    std::array<BiquadState, 2> lpf_state{};          // 4th-order Butterworth +/-4.5 kHz LPF
    AudioOutput audio_output{};

    // Half-cosine matched filter (two bits wide), built at construction.
    std::array<float, FLEN> mf_taps{};
    float mf_energy_ = 1.0f;
    float y_pwr_ = 0.0f;

    // DC blocker on the AM envelope.
    float dc_x1 = 0.0f;
    float dc_y1 = 0.0f;

    // MSK demod state.
    std::array<std::complex<float>, FLEN> inb{};
    int inb_idx = 0;
    std::complex<float> nco{1.0f, 0.0f};  // running carrier phasor
    std::complex<float> nco_step{1.0f, 0.0f};
    float base_s = 0.0f;  // 2*pi*CARRIER_HZ/INTRATE
    float df_max = 0.0f;  // 2*pi*PLL_DF_MAX_HZ/INTRATE
    float MskClk = 0.0f;
    float MskDf = 0.0f;
    bool mid_done = false;
    float mid_r = 0.0f;
    float prev_bitval = 0.0f;
    int MskS = 0;
    int renorm = 0;

    // Byte framing state.
    uint8_t outbits = 0;
    int nbits = 8;
    Acarsstate curr_state = WSYN;
    int parity_errors = 0;
    std::array<uint8_t, MAXPERR> parity_err_idx{};
    ACARSPacketMessage message{};

    void build_matched_filter();
    void update_nco_step();
    std::complex<float> eval_matched_filter(float* out_mag = nullptr) const;
    void consume_sample(float y);
    void put_bit(bool bit);
    void process_byte(uint8_t r);
    void reset_acars();
    uint8_t verify_and_fix_crc();
    void push_frame(bool has_terminator);

    /* NB: Threads should be the last members in the class definition. */
    BasebandThread baseband_thread{
        baseband_fs, this, baseband::Direction::Receive, /*auto_start*/ false};
    RSSIThread rssi_thread{};
};

#endif /*__PROC_ACARS_H__*/
