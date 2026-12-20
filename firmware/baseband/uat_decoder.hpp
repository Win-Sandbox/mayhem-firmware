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

#ifndef __UAT_DECODER_H__
#define __UAT_DECODER_H__

#include <array>
#include <cstddef>
#include <cstdint>

namespace uat {

// RTCA DO-282B constants.
static constexpr uint64_t kSyncMask = 0xFFFFFFFFFULL;        // 36-bit mask
static constexpr uint64_t kAdsbSyncWord = 0xEACDDA4E2ULL;    // ADS-B sync (MSB first)
static constexpr uint64_t kUplinkSyncWord = 0x153225B1DULL;  // Ground uplink sync (~ADS-B)
static constexpr size_t kSyncBits = 36;
static constexpr size_t kMaxSyncErrors = 3;

static constexpr size_t kAdsbBasicDataBytes = 18;
static constexpr size_t kAdsbBasicParityBytes = 12;
static constexpr size_t kAdsbBasicCodewordBytes = kAdsbBasicDataBytes + kAdsbBasicParityBytes;  // 30

static constexpr size_t kAdsbLongDataBytes = 34;
static constexpr size_t kAdsbLongParityBytes = 14;
static constexpr size_t kAdsbLongCodewordBytes = kAdsbLongDataBytes + kAdsbLongParityBytes;  // 48

static constexpr size_t kUplinkBlocks = 6;
static constexpr size_t kUplinkBlockDataBytes = 72;
static constexpr size_t kUplinkBlockParityBytes = 20;
static constexpr size_t kUplinkBlockCodewordBytes = kUplinkBlockDataBytes + kUplinkBlockParityBytes;  // 92
static constexpr size_t kUplinkRawBytes = kUplinkBlocks * kUplinkBlockCodewordBytes;                  // 552
static constexpr size_t kUplinkPayloadBytes = kUplinkBlocks * kUplinkBlockDataBytes;                  // 432

// RTCA DO-282B Reed-Solomon decoder over GF(256) with primitive polynomial 0x187
// and first consecutive root alpha^120.
class UatReedSolomon {
   public:
    static constexpr uint16_t kPrimPoly = 0x187;
    static constexpr uint8_t kFcr = 120;
    static constexpr size_t kMaxNRoots = 20;  // RS(92,72) has 20 parity bytes

    UatReedSolomon();

    // Decode shortened codeword `cw` of length `n` with `nroots` parity bytes in-place.
    // Returns number of corrected byte errors (>= 0), or -1 if uncorrectable.
    int decode(uint8_t* cw, size_t n, size_t nroots) const;

    // Encode `k` data bytes into `cw[0..k+nroots-1]` (used by host tests / verification).
    void encode(const uint8_t* data, size_t k, size_t nroots, uint8_t* cw) const;

    uint8_t gf_mul(uint8_t a, uint8_t b) const {
        if (a == 0 || b == 0) return 0;
        return exp_[static_cast<size_t>(log_[a]) + static_cast<size_t>(log_[b])];
    }

    uint8_t gf_inv(uint8_t a) const {
        return exp_[255u - log_[a]];
    }

    uint8_t gf_exp(size_t i) const {
        return exp_[i % 255u];
    }

   private:
    std::array<uint8_t, 510> exp_{};
    std::array<uint8_t, 256> log_{};
};

// Pure-integer UAT 978 MHz CPFSK demodulator and frame decoder.
// Expects 2 samples/bit (2,083,333 Hz for 1,041,666.67 bps, +/-312.5 kHz deviation).
class UatDemodulator {
   public:
    using FrameCallback = void (*)(
        void* ctx,
        const uint8_t* data,
        size_t length,
        bool is_uplink,
        uint8_t rs_errors,
        uint16_t rssi,
        int16_t freq_offset_hz);

    UatDemodulator(FrameCallback cb, void* ctx);

    void reset();
    void process_sample(int8_t i_sample, int8_t q_sample);

   private:
    enum class State : uint8_t {
        Searching,
        SyncPending,  // Allow 1-sample check for better timing phase before bit 0
        Collecting,
    };

    static constexpr size_t kHistLen = kSyncBits * 2;  // 72 discriminator samples (36 bits @ 2 sps)

    FrameCallback cb_{nullptr};
    void* ctx_{nullptr};
    UatReedSolomon rs_{};

    State state_{State::Searching};
    bool is_uplink_{false};
    uint8_t best_sync_errs_{0xFF};
    int32_t best_eye_{0};
    int32_t bit_threshold_{0};
    int16_t freq_offset_hz_{0};
    uint16_t rssi_est_{0};

    int32_t prev_i_{0};
    int32_t prev_q_{0};
    int32_t d_prev_{0};
    int32_t dc_est_{0};
    uint32_t env_est_{0};
    uint32_t sample_idx_{0};

    std::array<uint64_t, 2> sr_{};
    std::array<int32_t, kHistLen> d_hist_{};
    size_t hist_pos_{0};

    uint8_t phase_sample_{0};  // 0 or 1 within current collected bit
    uint8_t cur_byte_{0};
    uint8_t cur_bit_pos_{0};
    size_t target_bytes_{0};
    size_t bytes_collected_{0};
    bool tried_basic_rs_{false};

    std::array<uint8_t, kUplinkRawBytes> raw_buf_{};
    std::array<uint8_t, kUplinkPayloadBytes> uplink_out_{};

    void evaluate_sync(bool uplink, uint8_t errs, int32_t& out_thr, int32_t& out_eye, int16_t& out_cfo_hz) const;
    void finish_byte();
    void try_decode_uplink();
    void emit_frame(const uint8_t* data, size_t length, bool uplink, uint8_t rs_errors);
};

}  // namespace uat

#endif /*__UAT_DECODER_H__*/
