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

#include "portapack_shared_memory.hpp"
#include "proc_acars.hpp"
#include "dsp_fir_taps.hpp"
#include "audio_dma.hpp"

#include "event_m4.hpp"

#include <cmath>
#include <cstring>

#define SYN 0x16
#define SOH 0x01
#define STX 0x02
#define ETX 0x83
#define ETB 0x97
#define DEL 0x7f

static constexpr float kThreePiHalf = 4.71238898038f;     // 3*pi/2
static constexpr float kThreePiQuarter = 2.35619449019f;  // 3*pi/4
static constexpr float kTwoPi = 6.28318530718f;
static constexpr float kInvSqrt2 = 0.70710678118f;
static constexpr float kInv32768 = 1.0f / 32768.0f;

// Reflected CRC-16/CCITT (poly 0x8408), nibble lookup table (32 B ROM).
static constexpr uint16_t kCrc16Nibble[16] = {
    0x0000,
    0x1081,
    0x2102,
    0x3183,
    0x4204,
    0x5285,
    0x6306,
    0x7387,
    0x8408,
    0x9489,
    0xA50A,
    0xB58B,
    0xC60C,
    0xD68D,
    0xE70E,
    0xF78F,
};

static uint16_t acars_crc_update(uint16_t crc, uint8_t b) {
    crc ^= b;
    crc = static_cast<uint16_t>((crc >> 4) ^ kCrc16Nibble[crc & 0x0FU]);
    crc = static_cast<uint16_t>((crc >> 4) ^ kCrc16Nibble[crc & 0x0FU]);
    return crc;
}

static uint16_t acars_crc_compute(const char* data, size_t len, uint8_t crc0, uint8_t crc1) {
    uint16_t crc = 0x0000;
    for (size_t i = 0; i < len; i++)
        crc = acars_crc_update(crc, static_cast<uint8_t>(data[i]));
    crc = acars_crc_update(crc, crc0);
    crc = acars_crc_update(crc, crc1);
    return crc;
}

// Syndrome delta for flipping bit mask `mask` with `tail_zeros` bytes following it.
static uint16_t acars_crc_delta(size_t tail_zeros, uint8_t mask) {
    uint16_t crc = acars_crc_update(0x0000, mask);
    for (size_t i = 0; i < tail_zeros; i++)
        crc = acars_crc_update(crc, 0x00);
    return crc;
}

struct BiquadCoeffs {
    float b0;
    float b1;
    float b2;
    float a1;
    float a2;
};

// 4th-order Butterworth LPF at fs = 38.4 kHz, fc = 4.5 kHz (two cascaded 2nd-order sections).
static constexpr std::array<BiquadCoeffs, 2> kChannelLpfCoeffs{{
    {0.07993167f, 0.15986334f, 0.07993167f, -0.91450633f, 0.23423300f},
    {0.10304296f, 0.20608593f, 0.10304296f, -1.17892502f, 0.59109688f},
}};

ACARSProcessor::ACARSProcessor() {
    audio::dma::init_audio_out();

    decim_0.configure(taps_11k0_decim_0.taps);
    decim_1.configure(taps_11k0_decim_1.taps);
    audio_output.configure(false);

    base_s = kTwoPi * CARRIER_HZ / INTRATE;
    df_max = kTwoPi * PLL_DF_MAX_HZ / INTRATE;
    build_matched_filter();
    update_nco_step();
    reset_acars();

    baseband_thread.start();
}

void ACARSProcessor::build_matched_filter() {
    // Half-cosine matched filter for the 600 Hz tone offset, one bit wide;
    // negatives clamped to zero (acarsdec msk.c). At exactly 16 samples/bit the
    // oversampled filter phase is constant, so the decimated taps are fixed.
    const float c = kTwoPi * HALF_SPACING_HZ / INTRATE;
    const float centre = (FLEN - 1) / 2.0f;
    float energy = 0.0f;
    for (int i = 0; i < FLEN; i++) {
        float t = std::cos(c * (i - centre));
        const float tap = (t < 0.0f) ? 0.0f : t;
        mf_taps[i] = tap;
        energy += tap * tap;
    }
    mf_energy_ = energy;
}

void ACARSProcessor::update_nco_step() {
    // Carrier NCO rotates by -(base_s + MskDf) per sample.
    const float w = base_s + MskDf;
    nco_step = std::complex<float>(std::cos(w), -std::sin(w));
}

void ACARSProcessor::execute(const buffer_c8_t& buffer) {
    /* 2.4576 MHz, 2048 samples */

    const auto decim_0_out = decim_0.execute(buffer, dst_buffer);
    const auto decim_1_out = decim_1.execute(decim_0_out, dst_buffer);
    const auto decimator_out = decim_1_out;

    /* 38.4 kHz, 32 samples */
    feed_channel_stats(decimator_out);

    // Narrow +/-4.5 kHz complex Butterworth channel LPF before AM envelope detection
    // (replaces AM::execute to reject out-of-band noise and avoid int16 re-quantization).
    const size_t n = (decimator_out.count < audio.size()) ? decimator_out.count : audio.size();
    size_t out_n = 0;
    for (size_t i = 0; i < n; i++) {
        float re = static_cast<float>(decimator_out.p[i].real());
        float im = static_cast<float>(decimator_out.p[i].imag());
        for (size_t s = 0; s < kChannelLpfCoeffs.size(); s++) {
            const auto& c = kChannelLpfCoeffs[s];
            auto& st = lpf_state[s];
            const float yr = c.b0 * re + st.z1r;
            st.z1r = c.b1 * re - c.a1 * yr + st.z2r;
            st.z2r = c.b2 * re - c.a2 * yr;
            re = yr;

            const float yi = c.b0 * im + st.z1i;
            st.z1i = c.b1 * im - c.a1 * yi + st.z2i;
            st.z2i = c.b2 * im - c.a2 * yi;
            im = yi;
        }

        const float env = __builtin_sqrtf(re * re + im * im) * kInv32768;

        // DC blocker on the AM envelope (tau ~5.2 ms @ 38.4 kHz).
        // Feed DC-blocked audio to both the monitor resampler and the MSK demodulator.
        const float y = env - dc_x1 + DC_ALPHA * dc_y1;
        dc_x1 = env;
        dc_y1 = y;
        audio[i] = y;

        // Resample 38.4 kHz -> 24.0 kHz (exact 8:5 linear interpolation: 32 -> 20 samples).
        if (resample_phase <= 0 && out_n < audio_24k.size()) {
            const float t = static_cast<float>(5 + resample_phase) * 0.2f;
            audio_24k[out_n++] = prev_audio + (y - prev_audio) * t;
            resample_phase += 8;
        }
        resample_phase -= 5;
        prev_audio = y;
    }

    audio_output.write(buffer_f32_t{audio_24k.data(), out_n, 24000});

    for (size_t i = 0; i < n; i++) {
        consume_sample(audio[i]);
    }
}

std::complex<float> ACARSProcessor::eval_matched_filter(float* out_mag) const {
    std::complex<float> v{0.0f, 0.0f};
    for (int j = 0; j < FLEN; j++) {
        const float tap = mf_taps[j];
        if (tap > 0.0f) {
            v += tap * inb[(inb_idx + j) % FLEN];
        }
    }
    const float mag = std::abs(v);
    if (out_mag)
        *out_mag = mag;
    const float lvl = mag + 1e-8f;
    return v / lvl;
}

void ACARSProcessor::consume_sample(float y) {
    y_pwr_ += (y * y - y_pwr_) * 0.01f;

    // Mix down to baseband with the carrier NCO.
    nco *= nco_step;
    if (++renorm >= 1024) {
        renorm = 0;
        const float m = std::abs(nco);
        if (m > 0.0f) nco /= m;
    }
    inb[inb_idx] = y * nco;
    inb_idx = (inb_idx + 1) % FLEN;

    // Symbol clock decoupled from carrier frequency tracking.
    MskClk += base_s;

    // Mid-bit matched-filter sample for Gardner timing error detector.
    if (!mid_done && MskClk >= kThreePiQuarter - base_s * 0.5f) {
        mid_done = true;
        const std::complex<float> m = eval_matched_filter();
        const int s_next = (MskS + 1) & 3;
        if (s_next == 0) {
            mid_r = (m.real() - m.imag()) * kInvSqrt2;
        } else if (s_next == 1) {
            mid_r = (m.real() + m.imag()) * kInvSqrt2;
        } else if (s_next == 2) {
            mid_r = (-m.real() + m.imag()) * kInvSqrt2;
        } else {
            mid_r = (-m.real() - m.imag()) * kInvSqrt2;
        }
    }

    if (MskClk >= kThreePiHalf - base_s * 0.5f) {
        mid_done = false;
        float mf_mag = 0.0f;
        const std::complex<float> v = eval_matched_filter(&mf_mag);

        // Phase-differential bit decision (acarsdec msk.c).
        MskS++;
        float vo, dphi;
        if (MskS & 1) {
            vo = v.imag();
            dphi = (vo >= 0.0f) ? -v.real() : v.real();
        } else {
            vo = v.real();
            dphi = (vo >= 0.0f) ? v.imag() : -v.imag();
        }
        const float bitval = (MskS & 2) ? -vo : vo;
        put_bit(bitval > 0.0f);

        // Gardner timing error (active on bit transitions).
        const float t_err = mid_r * (bitval - prev_bitval);
        prev_bitval = bitval;

        if (dphi > 1.0f)
            dphi = 1.0f;
        else if (dphi < -1.0f)
            dphi = -1.0f;

        // 2nd-order PI carrier PLL: proportional phase nudge + clamped frequency integrator.
        // In WSYN with no strong coherent 1800 Hz tone, gently decay MskDf so thermal noise
        // cannot walk the carrier offset to the rail before a burst arrives.
        const bool weak_carrier = (curr_state == WSYN) && (mf_mag * mf_mag < 3.0f * mf_energy_ * y_pwr_);
        if (weak_carrier) {
            MskDf *= 0.999f;
            update_nco_step();
        } else {
            const float p_rad = PLL_KP * dphi;
            nco *= std::complex<float>(std::cos(p_rad), -std::sin(p_rad));

            MskDf += PLL_KI * dphi;
            if (MskDf > df_max)
                MskDf = df_max;
            else if (MskDf < -df_max)
                MskDf = -df_max;
            update_nco_step();
        }

        // Adjust symbol clock phase (clamped to +/- half sample).
        float t_adj = TIMING_KT * t_err;
        if (t_adj > base_s * 0.5f)
            t_adj = base_s * 0.5f;
        else if (t_adj < -base_s * 0.5f)
            t_adj = -base_s * 0.5f;
        MskClk += t_adj - kThreePiHalf;
    }
}

void ACARSProcessor::put_bit(bool bit) {
    outbits = (outbits >> 1) | (bit ? 0x80 : 0x00);
    if (--nbits <= 0) {
        process_byte(outbits);
    }
}

void ACARSProcessor::reset_acars() {
    curr_state = WSYN;
    nbits = 1;
    MskDf = 0.0f;
    update_nco_step();
    message.msg_len = 0;
    parity_errors = 0;
}

uint8_t ACARSProcessor::verify_and_fix_crc() {
    const size_t len = message.msg_len;
    const uint16_t base_crc = acars_crc_compute(message.message, len, message.crc[0], message.crc[1]);
    if (base_crc == 0)
        return 255;  // clean CRC

    // Keep only parity-error indices inside message[0..len-1] (DEL fallback trims last 3 bytes).
    uint8_t perr[MAXPERR]{};
    int n_perr = 0;
    const int tracked = (parity_errors < MAXPERR) ? parity_errors : MAXPERR;
    for (int i = 0; i < tracked; i++) {
        if (parity_err_idx[i] < len)
            perr[n_perr++] = parity_err_idx[i];
    }

    if (n_perr == 1) {
        // Parity-assisted 1-bit recovery in the single odd-parity-failing byte.
        const size_t tz = len + 1 - perr[0];
        for (int b = 0; b < 8; b++) {
            const uint8_t mask = static_cast<uint8_t>(1u << b);
            if ((base_crc ^ acars_crc_delta(tz, mask)) == 0) {
                message.message[perr[0]] = static_cast<char>(static_cast<uint8_t>(message.message[perr[0]]) ^ mask);
                return 254;
            }
        }
    } else if (n_perr == 0) {
        // CRC byte 1-bit flip recovery (no parity errors in TXT body).
        for (int ci = 0; ci < 2; ci++) {
            const size_t tz = static_cast<size_t>(1 - ci);
            for (int b = 0; b < 8; b++) {
                const uint8_t mask = static_cast<uint8_t>(1u << b);
                if ((base_crc ^ acars_crc_delta(tz, mask)) == 0) {
                    message.crc[ci] ^= mask;
                    return 254;
                }
            }
        }
    } else if (n_perr == 2) {
        // Parity-assisted 2-bit recovery across the two failing bytes (8x8 = 64 XOR checks).
        const size_t tz0 = len + 1 - perr[0];
        const size_t tz1 = len + 1 - perr[1];
        uint16_t d0[8]{};
        uint16_t d1[8]{};
        for (int b = 0; b < 8; b++) {
            const uint8_t mask = static_cast<uint8_t>(1u << b);
            d0[b] = acars_crc_delta(tz0, mask);
            d1[b] = acars_crc_delta(tz1, mask);
        }
        for (int b0 = 0; b0 < 8; b0++) {
            const uint16_t r0 = static_cast<uint16_t>(base_crc ^ d0[b0]);
            for (int b1 = 0; b1 < 8; b1++) {
                if ((r0 ^ d1[b1]) == 0) {
                    message.message[perr[0]] = static_cast<char>(static_cast<uint8_t>(message.message[perr[0]]) ^ (1u << b0));
                    message.message[perr[1]] = static_cast<char>(static_cast<uint8_t>(message.message[perr[1]]) ^ (1u << b1));
                    return 254;
                }
            }
        }
    }

    return 253;  // unfixable CRC error
}

void ACARSProcessor::push_frame(bool has_terminator) {
    if (message.msg_len < MIN_FRAME_LEN)
        return;
    const uint8_t st = verify_and_fix_crc();
    if (st == 253 && !has_terminator)
        return;  // drop unfixable DEL-fallback candidates to suppress noise spam
    message.state = st;
    shared_memory.application_queue.push(message);
}

void ACARSProcessor::process_byte(uint8_t r) {
    switch (curr_state) {
        case WSYN:
            if (r == SYN) {
                curr_state = SYN2;
                nbits = 8;
            } else if (r == (uint8_t)~SYN) {
                MskS ^= 2;  // inverted signal, flip polarity
                prev_bitval = -prev_bitval;
                curr_state = SYN2;
                nbits = 8;
            } else {
                nbits = 1;  // keep sliding one bit at a time
            }
            break;

        case SYN2:
            if (r == SYN) {
                curr_state = SOH1;
                nbits = 8;
            } else {
                reset_acars();
            }
            break;

        case SOH1:
            if (r == SOH) {
                curr_state = TXT;
                message.msg_len = 0;
                parity_errors = 0;
                nbits = 8;
            } else if (r == SYN) {
                nbits = 8;  // tolerate 3+ SYN bytes
            } else {
                reset_acars();
            }
            break;

        case TXT:
            nbits = 8;
            if (message.msg_len >= sizeof(message.message)) {
                reset_acars();
                break;
            }
            message.message[message.msg_len++] = r;
            if (!ParityCheck::parity_check(r)) {
                if (parity_errors < MAXPERR) {
                    parity_err_idx[parity_errors] = static_cast<uint8_t>(message.msg_len - 1);
                }
                parity_errors++;
                if (parity_errors > MAXPERR) {
                    reset_acars();
                    break;
                }
            }
            if (r == ETX || r == ETB) {
                curr_state = CRC1;
                break;
            }
            if (message.msg_len >= 17 && r == DEL) {
                // Fallback: no ETX/ETB seen, last bytes before DEL are the CRC.
                message.msg_len -= 3;
                message.crc[0] = message.message[message.msg_len];
                message.crc[1] = message.message[message.msg_len + 1];
                push_frame(false);
                reset_acars();
                break;
            }
            if (message.msg_len >= 247) {
                reset_acars();
                break;
            }
            break;

        case CRC1:
            message.crc[0] = r;
            curr_state = CRC2;
            nbits = 8;
            break;

        case CRC2:
            message.crc[1] = r;
            push_frame(true);
            curr_state = ACARS_END;
            nbits = 8;
            break;

        case ACARS_END:
        default:
            reset_acars();
            break;
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<ACARSProcessor>()};
    event_dispatcher.run();
    return 0;
}
