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

#include "uat_decoder.hpp"

#include <cstring>

namespace uat {

namespace {

// With CPFSK at 2.083333 Msps and +/-312.5 kHz deviation (dphi = +/-54 deg):
// d(bit) ~= +/-sin(54) + cos(54)*dphi_cfo -> cfo_hz ~= (fs/(2*pi)) * tan(54) * (thr/eye_half)
//        ~= 331573 * 1.37638 ~= 456371 Hz.
constexpr int32_t kCfoScaleHz = 456371;

inline uint8_t popcount36(uint64_t x) {
    return static_cast<uint8_t>(__builtin_popcountll(x & kSyncMask));
}

}  // namespace

UatReedSolomon::UatReedSolomon() {
    uint16_t x = 1;
    for (size_t i = 0; i < 255; ++i) {
        exp_[i] = static_cast<uint8_t>(x);
        exp_[i + 255] = static_cast<uint8_t>(x);
        log_[x] = static_cast<uint8_t>(i);
        x <<= 1;
        if (x & 0x100u) {
            x ^= kPrimPoly;
        }
    }
    log_[0] = 0;
}

void UatReedSolomon::encode(const uint8_t* data, size_t k, size_t nroots, uint8_t* cw) const {
    if (nroots == 0 || nroots > kMaxNRoots) return;

    // Build generator polynomial g(x) = prod_{j=0}^{nroots-1} (x + alpha^(fcr + j)).
    std::array<uint8_t, kMaxNRoots + 1> gen{};
    gen[0] = 1;
    for (size_t j = 0; j < nroots; ++j) {
        const uint8_t root = gf_exp(static_cast<size_t>(kFcr) + j);
        for (size_t m = j + 1; m > 0; --m) {
            gen[m] = static_cast<uint8_t>(gen[m - 1] ^ gf_mul(gen[m], root));
        }
        gen[0] = gf_mul(gen[0], root);
    }

    // Systematic division: parity[0] is coefficient of x^(nroots-1), parity[nroots-1] is x^0.
    std::array<uint8_t, kMaxNRoots> parity{};
    for (size_t i = 0; i < k; ++i) {
        const uint8_t fb = static_cast<uint8_t>(data[i] ^ parity[0]);
        for (size_t j = 0; j + 1 < nroots; ++j) {
            parity[j] = static_cast<uint8_t>(parity[j + 1] ^ gf_mul(fb, gen[nroots - 1 - j]));
        }
        parity[nroots - 1] = gf_mul(fb, gen[0]);
    }

    std::memcpy(cw, data, k);
    std::memcpy(cw + k, parity.data(), nroots);
}

int UatReedSolomon::decode(uint8_t* cw, size_t n, size_t nroots) const {
    if (n == 0 || n > 255 || nroots == 0 || nroots > kMaxNRoots || nroots >= n) {
        return -1;
    }

    // Compute syndromes S[j] = cw(alpha^(fcr + j)).
    std::array<uint8_t, kMaxNRoots> syn{};
    uint8_t syn_or = 0;
    for (size_t j = 0; j < nroots; ++j) {
        const uint8_t root = gf_exp(static_cast<size_t>(kFcr) + j);
        uint8_t s = 0;
        for (size_t i = 0; i < n; ++i) {
            s = static_cast<uint8_t>(gf_mul(s, root) ^ cw[i]);
        }
        syn[j] = s;
        syn_or |= s;
    }
    if (syn_or == 0) {
        return 0;
    }

    // Berlekamp-Massey algorithm to find error locator polynomial Lambda(x).
    std::array<uint8_t, kMaxNRoots + 1> lambda{};
    std::array<uint8_t, kMaxNRoots + 1> prev_lambda{};
    std::array<uint8_t, kMaxNRoots + 1> tmp{};
    lambda[0] = 1;
    prev_lambda[0] = 1;
    size_t l = 0;
    size_t m = 1;
    uint8_t b = 1;

    for (size_t r = 0; r < nroots; ++r) {
        uint8_t d = syn[r];
        for (size_t i = 1; i <= l; ++i) {
            if (lambda[i] != 0 && syn[r - i] != 0) {
                d ^= gf_mul(lambda[i], syn[r - i]);
            }
        }
        if (d == 0) {
            ++m;
        } else {
            tmp = lambda;
            const uint8_t coef = gf_mul(d, gf_inv(b));
            for (size_t i = 0; i + m <= nroots; ++i) {
                if (prev_lambda[i] != 0) {
                    lambda[i + m] ^= gf_mul(coef, prev_lambda[i]);
                }
            }
            if (2 * l <= r) {
                l = r + 1 - l;
                prev_lambda = tmp;
                b = d;
                m = 1;
            } else {
                ++m;
            }
        }
    }

    const size_t max_errors = nroots / 2;
    if (l == 0 || l > max_errors) {
        return -1;
    }

    // Chien search across valid shortened codeword positions i in [0, n - 1].
    std::array<uint8_t, kMaxNRoots / 2> err_pos{};
    std::array<uint8_t, kMaxNRoots / 2> err_exp{};
    size_t num_errs = 0;
    for (size_t i = 0; i < n; ++i) {
        const size_t exp_pos = (n - 1) - i;  // X_k = alpha^exp_pos
        const uint8_t x_inv = gf_exp(255u - exp_pos);
        uint8_t eval = lambda[0];
        uint8_t x_pow = 1;
        for (size_t j = 1; j <= l; ++j) {
            x_pow = gf_mul(x_pow, x_inv);
            if (lambda[j] != 0) {
                eval ^= gf_mul(lambda[j], x_pow);
            }
        }
        if (eval == 0) {
            if (num_errs >= max_errors) {
                return -1;
            }
            err_pos[num_errs] = static_cast<uint8_t>(i);
            err_exp[num_errs] = static_cast<uint8_t>(exp_pos);
            ++num_errs;
        }
    }

    if (num_errs != l) {
        return -1;
    }

    // Error evaluator polynomial Omega(x) = S(x) * Lambda(x) mod x^nroots.
    std::array<uint8_t, kMaxNRoots> omega{};
    for (size_t i = 0; i < nroots; ++i) {
        uint8_t sum = 0;
        for (size_t j = 0; j <= i && j <= l; ++j) {
            if (lambda[j] != 0 && syn[i - j] != 0) {
                sum ^= gf_mul(lambda[j], syn[i - j]);
            }
        }
        omega[i] = sum;
    }

    // Forney's formula with first consecutive root alpha^fcr:
    // Y_k = X_k^(1 - fcr) * Omega(X_k^-1) / Lambda'(X_k^-1).
    for (size_t k = 0; k < num_errs; ++k) {
        const size_t e = err_exp[k];
        const uint8_t x_inv = gf_exp(255u - e);

        uint8_t num = 0;
        uint8_t x_pow = 1;
        for (size_t j = 0; j < nroots; ++j) {
            if (omega[j] != 0) {
                num ^= gf_mul(omega[j], x_pow);
            }
            x_pow = gf_mul(x_pow, x_inv);
        }

        uint8_t den = 0;
        const uint8_t x_inv2 = gf_mul(x_inv, x_inv);
        x_pow = 1;
        for (size_t j = 1; j <= l; j += 2) {
            if (lambda[j] != 0) {
                den ^= gf_mul(lambda[j], x_pow);
            }
            x_pow = gf_mul(x_pow, x_inv2);
        }
        if (den == 0) {
            return -1;
        }

        // Compute X_k^(1 - fcr) = alpha^(e * (1 - fcr) mod 255).
        // Since 1 - fcr = -119 == 136 (mod 255).
        const size_t fcr_adj = (e * (255u + 1u - static_cast<size_t>(kFcr))) % 255u;
        const uint8_t mag = gf_mul(gf_exp(fcr_adj), gf_mul(num, gf_inv(den)));
        cw[err_pos[k]] ^= mag;
    }

    // Verify all syndromes are zero after correction to guard against miscorrection.
    for (size_t j = 0; j < nroots; ++j) {
        const uint8_t root = gf_exp(static_cast<size_t>(kFcr) + j);
        uint8_t s = 0;
        for (size_t i = 0; i < n; ++i) {
            s = static_cast<uint8_t>(gf_mul(s, root) ^ cw[i]);
        }
        if (s != 0) {
            return -1;
        }
    }

    return static_cast<int>(num_errs);
}

UatDemodulator::UatDemodulator(FrameCallback cb, void* ctx)
    : cb_{cb}, ctx_{ctx} {
    reset();
}

void UatDemodulator::reset() {
    state_ = State::Searching;
    is_uplink_ = false;
    best_sync_errs_ = 0xFF;
    best_eye_ = 0;
    bit_threshold_ = 0;
    freq_offset_hz_ = 0;
    rssi_est_ = 0;
    prev_i_ = 0;
    prev_q_ = 0;
    d_prev_ = 0;
    dc_est_ = 0;
    env_est_ = 0;
    sample_idx_ = 0;
    sr_.fill(0);
    d_hist_.fill(0);
    hist_pos_ = 0;
    phase_sample_ = 0;
    cur_byte_ = 0;
    cur_bit_pos_ = 0;
    target_bytes_ = 0;
    bytes_collected_ = 0;
    tried_basic_rs_ = false;
}

void UatDemodulator::evaluate_sync(
    bool uplink,
    uint8_t /*errs*/,
    int32_t& out_thr,
    int32_t& out_eye,
    int16_t& out_cfo_hz) const {
    const uint64_t sync = uplink ? kUplinkSyncWord : kAdsbSyncWord;
    int64_t sum1 = 0;
    int64_t sum0 = 0;
    int32_t cnt1 = 0;
    int32_t cnt0 = 0;

    // hist_pos_ points to the most recently written sample (end of bit 35).
    // Matched 2-sample sum for bit b (0=MSB..35=LSB) lives at offset -(35-b)*2 from hist_pos_.
    for (size_t b = 0; b < kSyncBits; ++b) {
        const size_t back = (kSyncBits - 1 - b) * 2;
        const size_t i0 = (hist_pos_ + kHistLen - back) % kHistLen;
        const size_t i1 = (i0 + kHistLen - 1) % kHistLen;
        const int32_t sym = d_hist_[i0] + d_hist_[i1];
        const bool bit = ((sync >> (kSyncBits - 1 - b)) & 1ULL) != 0;
        if (bit) {
            sum1 += sym;
            ++cnt1;
        } else {
            sum0 += sym;
            ++cnt0;
        }
    }

    const int32_t mean1 = (cnt1 > 0) ? static_cast<int32_t>(sum1 / cnt1) : 0;
    const int32_t mean0 = (cnt0 > 0) ? static_cast<int32_t>(sum0 / cnt0) : 0;
    out_thr = (mean1 + mean0) / 2;
    out_eye = mean1 - mean0;

    const int32_t eye_half = out_eye / 2;
    if (eye_half > 64) {
        int64_t cfo = (static_cast<int64_t>(out_thr) * kCfoScaleHz) / eye_half;
        if (cfo > 32767) cfo = 32767;
        if (cfo < -32768) cfo = -32768;
        out_cfo_hz = static_cast<int16_t>(cfo);
    } else {
        out_cfo_hz = 0;
    }
}

void UatDemodulator::process_sample(int8_t i_sample, int8_t q_sample) {
    const int32_t cur_i = static_cast<int32_t>(i_sample);
    const int32_t cur_q = static_cast<int32_t>(q_sample);

    // Quadrature FM discriminator: positive for +freq shift (bit 1), negative for -freq shift (bit 0).
    const int32_t d = prev_i_ * cur_q - prev_q_ * cur_i;
    prev_i_ = cur_i;
    prev_q_ = cur_q;

    const int32_t sym = d + d_prev_;
    d_prev_ = d;

    hist_pos_ = (hist_pos_ + 1) % kHistLen;
    d_hist_[hist_pos_] = d;

    const uint32_t pwr = static_cast<uint32_t>(cur_i * cur_i + cur_q * cur_q);
    if (pwr > env_est_) {
        env_est_ += (pwr - env_est_) >> 4;
    } else {
        env_est_ -= (env_est_ - pwr) >> 6;
    }

    // Update shift registers for both bit-timing phases (even / odd samples).
    const size_t phase = sample_idx_ & 1u;
    ++sample_idx_;
    const uint64_t bit_raw = (sym > dc_est_) ? 1ULL : 0ULL;
    sr_[phase] = ((sr_[phase] << 1) | bit_raw) & kSyncMask;

    if (state_ == State::Searching) {
        // Track slow CFO DC offset only when idle.
        dc_est_ += (sym - dc_est_) >> 10;

        // Require minimal signal energy to avoid false triggers on pure silence.
        if (env_est_ < 16u) {
            return;
        }

        const uint8_t e_adsb = popcount36(sr_[phase] ^ kAdsbSyncWord);
        const uint8_t e_up = popcount36(sr_[phase] ^ kUplinkSyncWord);
        if (e_adsb <= kMaxSyncErrors || e_up <= kMaxSyncErrors) {
            const bool up = (e_up < e_adsb);
            const uint8_t errs = up ? e_up : e_adsb;
            int32_t thr = 0;
            int32_t eye = 0;
            int16_t cfo = 0;
            evaluate_sync(up, errs, thr, eye, cfo);
            if (eye > 64) {
                is_uplink_ = up;
                best_sync_errs_ = errs;
                best_eye_ = eye;
                bit_threshold_ = thr;
                freq_offset_hz_ = cfo;
                rssi_est_ = static_cast<uint16_t>((env_est_ > 65535u) ? 65535u : env_est_);
                state_ = State::SyncPending;
                phase_sample_ = 0;
                cur_byte_ = 0;
                cur_bit_pos_ = 0;
                bytes_collected_ = 0;
                tried_basic_rs_ = false;
                target_bytes_ = up ? kUplinkRawBytes : kAdsbLongCodewordBytes;
            }
        }
        return;
    }

    if (state_ == State::SyncPending) {
        // Check the adjacent timing phase 1 sample later to lock onto the best eye center.
        const uint8_t e_adsb = popcount36(sr_[phase] ^ kAdsbSyncWord);
        const uint8_t e_up = popcount36(sr_[phase] ^ kUplinkSyncWord);
        if (e_adsb <= kMaxSyncErrors || e_up <= kMaxSyncErrors) {
            const bool up = (e_up < e_adsb);
            const uint8_t errs = up ? e_up : e_adsb;
            int32_t thr = 0;
            int32_t eye = 0;
            int16_t cfo = 0;
            evaluate_sync(up, errs, thr, eye, cfo);
            if (eye > 64 && (errs < best_sync_errs_ || (errs == best_sync_errs_ && eye > best_eye_))) {
                is_uplink_ = up;
                best_sync_errs_ = errs;
                best_eye_ = eye;
                bit_threshold_ = thr;
                freq_offset_hz_ = cfo;
                rssi_est_ = static_cast<uint16_t>((env_est_ > 65535u) ? 65535u : env_est_);
                target_bytes_ = up ? kUplinkRawBytes : kAdsbLongCodewordBytes;
                state_ = State::Collecting;
                // Sample n+2 is sample 0 of payload bit 0; sample n+3 completes bit 0.
                phase_sample_ = 0;
                return;
            }
        }

        // First phase won! The current sample IS sample 0 of payload bit 0.
        state_ = State::Collecting;
        phase_sample_ = 1;
        return;
    }

    // State::Collecting — decimate 2 samples/bit.
    if (phase_sample_ == 0) {
        phase_sample_ = 1;
        return;
    }
    phase_sample_ = 0;

    const uint8_t bit = (sym > bit_threshold_) ? 1u : 0u;
    cur_byte_ = static_cast<uint8_t>((cur_byte_ << 1) | bit);
    ++cur_bit_pos_;
    if (cur_bit_pos_ == 8) {
        cur_bit_pos_ = 0;
        finish_byte();
    }
}

void UatDemodulator::finish_byte() {
    raw_buf_[bytes_collected_++] = cur_byte_;
    cur_byte_ = 0;

    if (is_uplink_) {
        if (bytes_collected_ >= kUplinkRawBytes) {
            try_decode_uplink();
            state_ = State::Searching;
        }
        return;
    }

    // ADS-B: try Basic RS(30,18) early if MDB Type Code == 0.
    if (bytes_collected_ == kAdsbBasicCodewordBytes && !tried_basic_rs_) {
        if ((raw_buf_[0] >> 3) == 0) {
            tried_basic_rs_ = true;
            std::array<uint8_t, kAdsbBasicCodewordBytes> cw{};
            std::memcpy(cw.data(), raw_buf_.data(), kAdsbBasicCodewordBytes);
            const int errs = rs_.decode(cw.data(), kAdsbBasicCodewordBytes, kAdsbBasicParityBytes);
            if (errs >= 0 && (cw[0] >> 3) == 0) {
                emit_frame(cw.data(), kAdsbBasicDataBytes, false, static_cast<uint8_t>(errs));
                state_ = State::Searching;
                return;
            }
        }
    }

    if (bytes_collected_ >= kAdsbLongCodewordBytes) {
        // First try Long RS(48,34).
        std::array<uint8_t, kAdsbLongCodewordBytes> cw_long{};
        std::memcpy(cw_long.data(), raw_buf_.data(), kAdsbLongCodewordBytes);
        const int errs_long = rs_.decode(cw_long.data(), kAdsbLongCodewordBytes, kAdsbLongParityBytes);
        if (errs_long >= 0 && (cw_long[0] >> 3) != 0) {
            emit_frame(cw_long.data(), kAdsbLongDataBytes, false, static_cast<uint8_t>(errs_long));
            state_ = State::Searching;
            return;
        }

        // Fallback: try Basic RS(30,18) in case byte 0 type code had a bit error.
        if (!tried_basic_rs_) {
            std::array<uint8_t, kAdsbBasicCodewordBytes> cw_basic{};
            std::memcpy(cw_basic.data(), raw_buf_.data(), kAdsbBasicCodewordBytes);
            const int errs_basic = rs_.decode(cw_basic.data(), kAdsbBasicCodewordBytes, kAdsbBasicParityBytes);
            if (errs_basic >= 0 && (cw_basic[0] >> 3) == 0) {
                emit_frame(cw_basic.data(), kAdsbBasicDataBytes, false, static_cast<uint8_t>(errs_basic));
            }
        }
        state_ = State::Searching;
    }
}

void UatDemodulator::try_decode_uplink() {
    std::array<uint8_t, kUplinkBlockCodewordBytes> block{};
    uint32_t total_errs = 0;

    for (size_t b = 0; b < kUplinkBlocks; ++b) {
        for (size_t i = 0; i < kUplinkBlockCodewordBytes; ++i) {
            block[i] = raw_buf_[i * kUplinkBlocks + b];
        }
        const int errs = rs_.decode(block.data(), kUplinkBlockCodewordBytes, kUplinkBlockParityBytes);
        if (errs < 0) {
            return;
        }
        total_errs += static_cast<uint32_t>(errs);
        std::memcpy(uplink_out_.data() + b * kUplinkBlockDataBytes, block.data(), kUplinkBlockDataBytes);
    }

    emit_frame(
        uplink_out_.data(),
        kUplinkPayloadBytes,
        true,
        static_cast<uint8_t>(total_errs > 255u ? 255u : total_errs));
}

void UatDemodulator::emit_frame(const uint8_t* data, size_t length, bool uplink, uint8_t rs_errors) {
    if (cb_) {
        cb_(ctx_, data, length, uplink, rs_errors, rssi_est_, freq_offset_hz_);
    }
}

}  // namespace uat
