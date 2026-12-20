/*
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

#include "vdl2_decoder.hpp"

#include <cmath>
#include <cstring>

namespace vdl2 {

namespace {

constexpr float PI = 3.14159265359f;
constexpr float TWO_PI = 2.0f * PI;
constexpr float PI_4 = PI / 4.0f;

// Header: 3 reserved bits, the transmission length (17 bits, least significant first) and
// 5 FEC bits; each row is a parity check over the 25 bits as sent.
constexpr uint32_t HEADER_CHECKS[5] = {
    0b0000000011111111111110000,
    0b0011111100001111111101000,
    0b1100011100110000111100100,
    0b1101101101010011001100010,
    0b0110100111100101010100001,
};
constexpr size_t HEADER_BITS = 25;
constexpr uint32_t HEADER_MASK = (1u << 22) - 1;  // without the reserved bits
constexpr uint16_t SCRAMBLER_SEED = 0x6959;

// The training sequence after the ramp-up: phase after each symbol, in steps of pi/4.
constexpr int8_t PREAMBLE_PHASE[16] = {0, 3, -3, 1, 1, 2, 0, 4, -3, 4, -2, 3, 1, -2, -3, 0};

constexpr float INV_SQRT2 = 0.70710678118f;

constexpr std::complex<float> preamble_diff_conj(const int step) {
    switch (step & 7) {
        case 0:
            return {1.0f, 0.0f};
        case 1:
            return {INV_SQRT2, -INV_SQRT2};
        case 2:
            return {0.0f, -1.0f};
        case 3:
            return {-INV_SQRT2, -INV_SQRT2};
        case 4:
            return {-1.0f, 0.0f};
        case 5:
            return {-INV_SQRT2, INV_SQRT2};
        case 6:
            return {0.0f, 1.0f};
        default:
            return {INV_SQRT2, INV_SQRT2};
    }
}

constexpr std::array<std::complex<float>, 15> PREAMBLE_DIFF_CONJ{{
    preamble_diff_conj(PREAMBLE_PHASE[1] - PREAMBLE_PHASE[0]),
    preamble_diff_conj(PREAMBLE_PHASE[2] - PREAMBLE_PHASE[1]),
    preamble_diff_conj(PREAMBLE_PHASE[3] - PREAMBLE_PHASE[2]),
    preamble_diff_conj(PREAMBLE_PHASE[4] - PREAMBLE_PHASE[3]),
    preamble_diff_conj(PREAMBLE_PHASE[5] - PREAMBLE_PHASE[4]),
    preamble_diff_conj(PREAMBLE_PHASE[6] - PREAMBLE_PHASE[5]),
    preamble_diff_conj(PREAMBLE_PHASE[7] - PREAMBLE_PHASE[6]),
    preamble_diff_conj(PREAMBLE_PHASE[8] - PREAMBLE_PHASE[7]),
    preamble_diff_conj(PREAMBLE_PHASE[9] - PREAMBLE_PHASE[8]),
    preamble_diff_conj(PREAMBLE_PHASE[10] - PREAMBLE_PHASE[9]),
    preamble_diff_conj(PREAMBLE_PHASE[11] - PREAMBLE_PHASE[10]),
    preamble_diff_conj(PREAMBLE_PHASE[12] - PREAMBLE_PHASE[11]),
    preamble_diff_conj(PREAMBLE_PHASE[13] - PREAMBLE_PHASE[12]),
    preamble_diff_conj(PREAMBLE_PHASE[14] - PREAMBLE_PHASE[13]),
    preamble_diff_conj(PREAMBLE_PHASE[15] - PREAMBLE_PHASE[14]),
}};

// Phase change in steps of pi/4 -> the three bits it carries, first bit first.
constexpr uint8_t GRAY[8] = {0, 1, 3, 2, 6, 7, 5, 4};

uint8_t parity(uint32_t v) {
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1;
}

uint8_t header_syndrome(const uint32_t header) {
    uint8_t s = 0;
    for (size_t i = 0; i < 5; i++)
        s |= parity(header & HEADER_CHECKS[i]) << (4 - i);
    return s;
}

uint32_t reverse_bits(uint32_t v, const size_t bits) {
    uint32_t r = 0;
    for (size_t i = 0; i < bits; i++) {
        r = (r << 1) | (v & 1);
        v >>= 1;
    }
    return r;
}

size_t fec_octets_for(const size_t block_octets) {
    if (block_octets < 3) return 0;
    if (block_octets < 31) return 2;
    if (block_octets < 68) return 4;
    return 6;
}

// X.25 FCS over a frame including its FCS: 0xF0B8 when it is right.
uint16_t crc_x25(const uint8_t* data, const size_t length) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (size_t b = 0; b < 8; b++)
            crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    return crc;
}

float wrap(float a) {
    while (a > PI) a -= TWO_PI;
    while (a <= -PI) a += TWO_PI;
    return a;
}

// atan2 to within about 0.005 rad, much cheaper than atan2f.
float fast_atan2(const float y, const float x) {
    const float ax = fabsf(x), ay = fabsf(y);
    if (ax < 1e-20f && ay < 1e-20f) return 0.0f;
    const float a = (ax < ay) ? ax / ay : ay / ax;
    const float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = PI / 2.0f - r;
    if (x < 0.0f) r = PI - r;
    return (y < 0.0f) ? -r : r;
}

}  // namespace

// --- Reed-Solomon -------------------------------------------------------------------------

ReedSolomon::ReedSolomon() {
    uint16_t x = 1;
    for (size_t i = 0; i < 255; i++) {
        exp_[i] = x;
        log_[x] = i;
        x <<= 1;
        if (x & 0x100) x ^= 0x187;
    }
    for (size_t i = 255; i < exp_.size(); i++)
        exp_[i] = exp_[i - 255];
}

uint8_t ReedSolomon::mul(const uint8_t a, const uint8_t b) const {
    return (a && b) ? exp_[log_[a] + log_[b]] : 0;
}

uint8_t ReedSolomon::div(const uint8_t a, const uint8_t b) const {
    return a ? exp_[(log_[a] + 255 - log_[b]) % 255] : 0;
}

uint8_t ReedSolomon::pow(int e) const {
    e %= 255;
    if (e < 0) e += 255;
    return exp_[e];
}

// Errors and erasures: Berlekamp-Massey started from the erasure locator, Chien search,
// Forney. Position j of the array is the coefficient of x^(254 - j), its locator alpha^(254 - j).
// Atomic: data[] is only modified after all roots are validated (including shortened padding).
int ReedSolomon::decode(uint8_t* data, const uint8_t* erasures, const size_t erasure_count, const size_t data_len) const {
    uint8_t s[NROOTS];
    bool all_zero = true;
    for (size_t i = 0; i < NROOTS; i++) {
        const uint8_t root = pow(FCR + i);
        uint8_t v = 0;
        for (size_t j = 0; j < RS_N; j++)
            v = mul(v, root) ^ data[j];
        s[i] = v;
        all_zero &= v == 0;
    }
    if (all_zero)
        return 0;
    if (erasure_count > NROOTS)
        return -1;

    // Lambda(x) = prod (1 - X_e x) over the erasures, lowest power first
    uint8_t lambda[NROOTS + 1]{1};
    for (size_t e = 0; e < erasure_count; e++) {
        const uint8_t xe = pow(RS_N - 1 - erasures[e]);
        for (size_t i = e + 1; i > 0; i--)
            lambda[i] ^= mul(xe, lambda[i - 1]);
    }
    uint8_t b[NROOTS + 1];
    memcpy(b, lambda, sizeof(b));
    size_t l = erasure_count;

    for (size_t r = erasure_count + 1; r <= NROOTS; r++) {
        uint8_t delta = 0;
        for (size_t i = 0; i < r; i++)
            delta ^= mul(lambda[i], s[r - 1 - i]);
        // b <- x * b, and Lambda <- Lambda - delta * x * b_old
        uint8_t xb[NROOTS + 1]{0};
        for (size_t i = NROOTS; i > 0; i--)
            xb[i] = b[i - 1];
        if (delta == 0) {
            memcpy(b, xb, sizeof(b));
            continue;
        }
        uint8_t t[NROOTS + 1];
        for (size_t i = 0; i <= NROOTS; i++)
            t[i] = lambda[i] ^ mul(delta, xb[i]);
        if (2 * l <= r + erasure_count - 1) {
            l = r + erasure_count - l;
            for (size_t i = 0; i <= NROOTS; i++)
                b[i] = div(lambda[i], delta);
        } else {
            memcpy(b, xb, sizeof(b));
        }
        memcpy(lambda, t, sizeof(lambda));
    }

    size_t degree = 0;
    for (size_t i = 0; i <= NROOTS; i++)
        if (lambda[i]) degree = i;
    // Enforce RS error+erasure bound: 2 * t + e <= NROOTS where degree = t + e.
    if (degree == 0 || degree > NROOTS || 2 * degree > NROOTS + erasure_count)
        return -1;

    // Omega(x) = S(x) Lambda(x) mod x^NROOTS
    uint8_t omega[NROOTS]{0};
    for (size_t i = 0; i < NROOTS; i++)
        for (size_t j = 0; j <= i; j++)
            omega[i] ^= mul(s[i - j], lambda[j]);

    uint8_t err_pos[NROOTS]{};
    uint8_t err_val[NROOTS]{};
    size_t found = 0;
    for (size_t j = 0; j < RS_N; j++) {
        const int power = RS_N - 1 - j;
        const uint8_t x_inv = pow(-power);
        uint8_t v = 0, xp = 1;
        for (size_t i = 0; i <= degree; i++) {
            v ^= mul(lambda[i], xp);
            xp = mul(xp, x_inv);
        }
        if (v)
            continue;
        // Reject roots inside zero-padded shortened columns [data_len, RS_K).
        if (j >= data_len && j < RS_K)
            return -1;
        // Forney: e = X^(1-FCR) Omega(X^-1) / Lambda'(X^-1)
        uint8_t num = 0, den = 0;
        xp = 1;
        for (size_t i = 0; i < NROOTS; i++) {
            num ^= mul(omega[i], xp);
            xp = mul(xp, x_inv);
        }
        xp = 1;
        for (size_t i = 1; i <= degree; i += 2) {
            den ^= mul(lambda[i], xp);
            xp = mul(xp, mul(x_inv, x_inv));
        }
        if (!den || found >= NROOTS)
            return -1;
        err_pos[found] = static_cast<uint8_t>(j);
        err_val[found] = mul(pow(power * (1 - FCR)), div(num, den));
        found++;
    }
    if (found != degree)
        return -1;
    for (size_t i = 0; i < found; i++)
        data[err_pos[i]] ^= err_val[i];
    return static_cast<int>(found);
}

// --- Burst decoder ------------------------------------------------------------------------

BurstDecoder::BurstDecoder(FrameHandler handler, void* context)
    : handler_{handler}, context_{context} {
    // Only single bit errors outside the reserved bits are corrected; other syndromes stay 0.
    for (size_t bit = 0; bit < 22; bit++)
        header_errors_[header_syndrome(1u << bit)] = 1u << bit;
}

void BurstDecoder::start() {
    state_ = State::Header;
    lfsr_ = SCRAMBLER_SEED;
    header_ = 0;
    count_ = 0;
}

bool BurstDecoder::bit(uint8_t b, const uint8_t quality) {
    const uint8_t s = (lfsr_ ^ (lfsr_ >> 14)) & 1;
    lfsr_ = (lfsr_ >> 1) | (s << 14);
    b ^= s;

    if (state_ == State::Header) {
        header_ = (header_ << 1) | b;
        if (++count_ < HEADER_BITS)
            return true;
        return header_done();
    }

    const size_t oct = count_ >> 3;
    buffer_[oct] |= static_cast<uint8_t>(b << (count_ & 7));
    if (quality < quality_[oct])
        quality_[oct] = quality;
    if (++count_ < 8 * (octets_ + fec_octets_))
        return true;
    decode_data();
    return false;
}

bool BurstDecoder::header_done() {
    uint32_t h = header_ & HEADER_MASK;  // the reserved symbol carries nothing
    const uint8_t syndrome = header_syndrome(h);
    if (syndrome) {
        if (!header_errors_[syndrome])
            return false;
        h ^= header_errors_[syndrome];
    }
    data_bits_ = reverse_bits(h >> 5, 17);
    if (data_bits_ == 0 || data_bits_ > MAX_DATA_BITS)
        return false;

    octets_ = (data_bits_ + 7) / 8;
    blocks_ = (octets_ + RS_K - 1) / RS_K;
    last_block_ = octets_ - (blocks_ - 1) * RS_K;
    last_fec_ = fec_octets_for(last_block_);
    fec_octets_ = (blocks_ - 1) * (RS_N - RS_K) + last_fec_;
    if (fec_octets_ == 0)
        return false;

    buffer_.fill(0);
    quality_.fill(255);
    state_ = State::Data;
    count_ = 0;
    bursts_++;
    return true;
}

void BurstDecoder::decode_data() {
    // Data octets go down the columns, one octet per block; the short last block drops out
    // once it is full. The FEC octets follow the same way in the last six columns.
    for (auto& row : blocks_table_)
        row.fill(0);
    size_t i = 0;
    for (size_t col = 0; col < RS_K && i < octets_; col++)
        for (size_t row = 0; row < blocks_ && i < octets_; row++)
            if (row != blocks_ - 1 || col < last_block_)
                blocks_table_[row][col] = buffer_[i++];
    for (size_t col = 0; col < RS_N - RS_K; col++)
        for (size_t row = 0; row < blocks_; row++)
            if (row != blocks_ - 1 || col < last_fec_)
                blocks_table_[row][RS_K + col] = buffer_[i++];

    // Rebuild the AVLC bit stream from the corrected blocks, in place of the received octets.
    size_t out = 0;
    for (size_t row = 0; row < blocks_; row++) {
        const bool last = row == blocks_ - 1;
        const size_t n = last ? last_block_ : RS_K;
        const size_t fec = last ? last_fec_ : RS_N - RS_K;
        if (fec) {
            constexpr size_t NROOTS = RS_N - RS_K;
            uint8_t erasures[NROOTS]{};
            const size_t trailing = NROOTS - fec;
            for (size_t e = 0; e < trailing; e++)
                erasures[e] = static_cast<uint8_t>(RS_K + fec + e);

            int rc = rs_.decode(blocks_table_[row].data(), erasures, trailing, n);
            if (rc < 0) {
                // Soft-quality erasure retry: map worst-margin octets in this RS block.
                uint8_t row_qual[RS_N];
                memset(row_qual, 255, sizeof(row_qual));
                size_t qi = 0;
                for (size_t col = 0; col < RS_K && qi < octets_; col++) {
                    for (size_t r = 0; r < blocks_ && qi < octets_; r++) {
                        if (r != blocks_ - 1 || col < last_block_) {
                            if (r == row)
                                row_qual[col] = quality_[qi];
                            qi++;
                        }
                    }
                }
                for (size_t col = 0; col < NROOTS; col++) {
                    for (size_t r = 0; r < blocks_; r++) {
                        if (r != blocks_ - 1 || col < last_fec_) {
                            if (r == row)
                                row_qual[RS_K + col] = quality_[qi];
                            qi++;
                        }
                    }
                }

                // Select up to `fec` lowest-quality transmitted positions (ascending quality).
                uint8_t worst_pos[NROOTS]{};
                uint8_t worst_q[NROOTS]{};
                bool used[RS_N]{};
                size_t num_worst = 0;
                for (size_t slot = 0; slot < fec; slot++) {
                    uint8_t best_q = 255;
                    size_t best_j = RS_N;
                    for (size_t j = 0; j < n; j++) {
                        if (!used[j] && row_qual[j] <= best_q) {
                            best_q = row_qual[j];
                            best_j = j;
                        }
                    }
                    for (size_t j = RS_K; j < RS_K + fec; j++) {
                        if (!used[j] && row_qual[j] <= best_q) {
                            best_q = row_qual[j];
                            best_j = j;
                        }
                    }
                    if (best_j == RS_N)
                        break;
                    used[best_j] = true;
                    worst_pos[num_worst] = static_cast<uint8_t>(best_j);
                    worst_q[num_worst] = best_q;
                    num_worst++;
                }

                // Retry marking worst 2, then 4 (and up to NROOTS - trailing when genuinely low-quality).
                for (size_t extra = 2; extra <= fec && extra <= num_worst; extra += 2) {
                    if (extra == NROOTS && worst_q[extra - 1] >= 200)
                        break;
                    for (size_t e = 0; e < extra; e++)
                        erasures[trailing + e] = worst_pos[e];
                    rc = rs_.decode(blocks_table_[row].data(), erasures, trailing + extra, n);
                    if (rc >= 0)
                        break;
                }
            }
            if (rc < 0)
                return;
        }
        memcpy(&buffer_[out], blocks_table_[row].data(), n);
        out += n;
    }
    deframe(buffer_.data(), data_bits_);
}

// HDLC: frames between 0x7E flags, a 0 stuffed after five ones, bits least significant first.
void BurstDecoder::deframe(const uint8_t* data, const size_t bits) {
    size_t frame_bits = 0;
    uint8_t ones = 0;
    for (size_t i = 0; i < bits; i++) {
        const uint8_t b = (data[i >> 3] >> (i & 7)) & 1;
        if (b) {
            if (++ones > 6) {
                // Abort sequence: discard current frame and keep scanning for subsequent flags.
                ones = 7;
                frame_bits = 0;
                continue;
            }
        } else {
            if (ones >= 7) {  // trailing zero after abort sequence
                ones = 0;
                frame_bits = 0;
                continue;
            }
            if (ones == 5) {  // stuffed
                ones = 0;
                continue;
            }
            if (ones == 6) {  // flag: the frame ends before its 0111111
                const size_t len_bits = (frame_bits >= 7) ? frame_bits - 7 : 0;
                const size_t len = len_bits / 8;
                if (len_bits % 8 == 0 && len > 2 && crc_x25(frame_.data(), len) == 0xF0B8) {
                    frames_++;
                    handler_(context_, frame_.data(), len - 2);
                }
                frame_bits = 0;
                ones = 0;
                continue;
            }
            ones = 0;
        }
        if (frame_bits >= 8 * frame_.size()) {
            frame_bits = 0;
            ones = 0;
            continue;
        }
        if ((frame_bits & 7) == 0)
            frame_[frame_bits >> 3] = 0;
        frame_[frame_bits >> 3] |= b << (frame_bits & 7);
        frame_bits++;
    }
}

// --- Demodulator --------------------------------------------------------------------------

// 4-point Catmull-Rom cubic interpolation for sub-sample accuracy without jitter.
std::complex<float> Demodulator::at(const uint32_t n, const float t) const {
    const auto p0 = iq_[(n - 1) & (BUFFER - 1)];
    const auto p1 = iq_[n & (BUFFER - 1)];
    const auto p2 = iq_[(n + 1) & (BUFFER - 1)];
    const auto p3 = iq_[(n + 2) & (BUFFER - 1)];
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float w0 = 0.5f * (-t + 2.0f * t2 - t3);
    const float w1 = 0.5f * (2.0f - 5.0f * t2 + 3.0f * t3);
    const float w2 = 0.5f * (t + 4.0f * t2 - 3.0f * t3);
    const float w3 = 0.5f * (-t2 + t3);
    return p0 * w0 + p1 * w1 + p2 * w2 + p3 * w3;
}

std::complex<float> Demodulator::at_rel(const uint32_t base, const float rel) const {
    const int32_t rel_i = static_cast<int32_t>(floorf(rel));
    const float f = rel - static_cast<float>(rel_i);
    return at(base + static_cast<uint32_t>(rel_i), f);
}

// Amplitude-weighted normalized complex differential correlation against the 16-symbol
// training sequence ending at `base + frac`. Handles CFO up to +/-5.25 kHz with zero
// phase-unwrap cycle slips.
float Demodulator::preamble_corr(const uint32_t base, const float frac, float& phase_step, float& avg_pwr) const {
    std::complex<float> prev = at_rel(base, frac - static_cast<float>(PREAMBLE - 1) * SPS);
    float prev_pwr = std::norm(prev);
    float denom_first = 0.0f;
    float denom_second = 0.0f;
    std::complex<float> corr{0.0f, 0.0f};
    for (size_t k = 1; k < PREAMBLE; k++) {
        const float rel = frac - static_cast<float>(PREAMBLE - 1 - k) * SPS;
        const std::complex<float> cur = at_rel(base, rel);
        const float cur_pwr = std::norm(cur);
        const float term_pwr = 0.5f * (prev_pwr + cur_pwr);
        corr += (cur * std::conj(prev)) * PREAMBLE_DIFF_CONJ[k - 1];
        if (k < PREAMBLE / 2)
            denom_first += term_pwr;
        else
            denom_second += term_pwr;
        prev = cur;
        prev_pwr = cur_pwr;
    }
    const float denom = denom_first + denom_second;
    avg_pwr = denom / static_cast<float>(PREAMBLE - 1);
    if (denom < 1e-6f) {
        phase_step = 0.0f;
        return 0.0f;
    }
    // Reject partial ramp-up / ramp-down bursts where one half of the preamble is silent.
    if (denom_first < 0.25f * denom_second || denom_second < 0.25f * denom_first) {
        phase_step = 0.0f;
        return 0.0f;
    }
    phase_step = atan2f(corr.imag(), corr.real());
    return std::abs(corr) / denom;
}

void Demodulator::execute(const std::complex<float> sample) {
    n_++;
    iq_[n_ & (BUFFER - 1)] = sample;

    const float p = std::norm(sample);
    power_ += (p - power_) * 0.02f;
    // The noise floor follows the quiet level down quickly and up slowly.
    noise_ = (power_ < noise_) ? power_ : noise_ + (power_ - noise_) * 0.00002f;

    if (state_ == State::Symbols) {
        symbols();
        return;
    }

    // Only look for a preamble well above the noise (and with full ring buffer history).
    if (power_ < 3.0f * noise_ || n_ < BUFFER) {
        corr_[0] = corr_[1] = corr_[2] = 0.0f;
        return;
    }
    corr_[2] = corr_[1];
    corr_[1] = corr_[0];
    float dummy_slope = 0.0f;
    float dummy_pwr = 0.0f;
    // Delay evaluation center to (n_ - 2) so Catmull-Rom +/-0.75-sample refinement stays <= n_.
    corr_[0] = preamble_corr(n_ - 2, 0.0f, dummy_slope, dummy_pwr);

    // At a local maximum above threshold: refine sub-sample timing peak and lock on.
    if (corr_[1] >= SYNC_CORR_THRESH && corr_[1] >= corr_[0] && corr_[1] > corr_[2]) {
        const uint32_t center = n_ - 3;  // sample corresponding to corr_[1]
        const float d = corr_[2] - 2.0f * corr_[1] + corr_[0];
        float coarse = (d < 0.0f) ? 0.5f * (corr_[2] - corr_[0]) / d : 0.0f;
        if (coarse > 0.5f) coarse = 0.5f;
        if (coarse < -0.5f) coarse = -0.5f;

        // 3-point parabolic refinement at coarse - 0.25, coarse, coarse + 0.25 samples.
        float s_m = 0.0f, p_m = 0.0f;
        float s_0 = 0.0f, p_0 = 0.0f;
        float s_p = 0.0f, p_p = 0.0f;
        const float c_m = preamble_corr(center, coarse - 0.25f, s_m, p_m);
        const float c_0 = preamble_corr(center, coarse, s_0, p_0);
        const float c_p = preamble_corr(center, coarse + 0.25f, s_p, p_p);

        float best_frac = coarse;
        float best_slope = s_0;
        float best_pwr = p_0;
        const float df = c_m - 2.0f * c_0 + c_p;
        if (df < 0.0f) {
            float fine = 0.25f * 0.5f * (c_m - c_p) / df;
            if (fine > 0.25f) fine = 0.25f;
            if (fine < -0.25f) fine = -0.25f;
            best_frac = coarse + fine;
            preamble_corr(center, best_frac, best_slope, best_pwr);
        } else if (c_m > c_0 && c_m >= c_p) {
            best_frac = coarse - 0.25f;
            best_slope = s_m;
            best_pwr = p_m;
        } else if (c_p > c_0 && c_p > c_m) {
            best_frac = coarse + 0.25f;
            best_slope = s_p;
            best_pwr = p_p;
        }

        on_sync(center, best_frac, best_slope, best_pwr);
    }
}

void Demodulator::on_sync(const uint32_t n, const float fraction, const float phase_step, const float avg_pwr) {
    // Normalize fraction into [0, 1).
    uint32_t base = n;
    float f = fraction;
    while (f < 0.0f) {
        base--;
        f += 1.0f;
    }
    while (f >= 1.0f) {
        base++;
        f -= 1.0f;
    }
    prev_iq_ = at(base, f);
    prev_phase_ = fast_atan2(prev_iq_.imag(), prev_iq_.real());
    prev_n_ = base;
    prev_frac_ = f;
    sync_phase_step_ = phase_step;
    phase_step_ = phase_step;
    last_offset_hz_ = phase_step * 10500.0f / TWO_PI;
    burst_pwr_ = (avg_pwr > 0.0f) ? avg_pwr : power_;
    low_pwr_count_ = 0;
    syncs_++;

    const float mid_off = f + 0.5f * SPS;
    const uint32_t m_adv = static_cast<uint32_t>(mid_off);
    mid_n_ = base + m_adv;
    mid_frac_ = mid_off - static_cast<float>(m_adv);

    const float next_off = f + SPS;
    const uint32_t n_adv = static_cast<uint32_t>(next_off);
    next_n_ = base + n_adv;
    next_frac_ = next_off - static_cast<float>(n_adv);

    corr_[0] = corr_[1] = corr_[2] = 0.0f;
    burst_.start();
    state_ = State::Symbols;
    symbols();
}

void Demodulator::symbols() {
    // Wait until next_n_ + 2 is available for 4-point Catmull-Rom interpolation.
    while (static_cast<int32_t>(n_ - (next_n_ + 2)) >= 0) {
        const auto c = at(next_n_, next_frac_);
        const float sym_pwr = std::norm(c);

        // Early burst abort on sustained power drop so false syncs never deafen the receiver.
        if (sym_pwr < 2.0f * noise_ || sym_pwr < 0.08f * burst_pwr_) {
            if (++low_pwr_count_ >= POWER_DROP_SYMS) {
                state_ = State::Search;
                corr_[0] = corr_[1] = corr_[2] = 0.0f;
                return;
            }
        } else {
            low_pwr_count_ = 0;
            burst_pwr_ += (sym_pwr - burst_pwr_) * 0.01f;
        }

        const float ph = fast_atan2(c.imag(), c.real());
        float d = ph - prev_phase_ - phase_step_;
        while (d < 0.0f) d += TWO_PI;
        while (d >= TWO_PI) d -= TWO_PI;
        const int sym = static_cast<int>(d / PI_4 + 0.5f) & 7;
        const uint8_t bits = GRAY[sym];
        const float phase_err = wrap(d - static_cast<float>(sym) * PI_4);

        // Soft quality (0 = decision boundary, 255 = ideal phase center), attenuated on deep fades.
        float margin = 1.0f - fabsf(phase_err) * (8.0f / PI);
        if (margin < 0.0f) margin = 0.0f;
        const float fade_ref = 0.25f * burst_pwr_;
        if (sym_pwr < fade_ref && fade_ref > 1e-6f)
            margin *= sym_pwr / fade_ref;
        const uint8_t qual = static_cast<uint8_t>(margin * 255.0f + 0.5f);

        float t_adj = 0.0f;
        if (sym_pwr > fade_ref) {
            // Decision-directed carrier frequency tracking (eliminates preamble CFO bias).
            phase_step_ += PLL_FREQ_GAIN * phase_err;
            if (phase_step_ > sync_phase_step_ + MAX_CFO_DRIFT_RAD)
                phase_step_ = sync_phase_step_ + MAX_CFO_DRIFT_RAD;
            else if (phase_step_ < sync_phase_step_ - MAX_CFO_DRIFT_RAD)
                phase_step_ = sync_phase_step_ - MAX_CFO_DRIFT_RAD;
            last_offset_hz_ = phase_step_ * 10500.0f / TWO_PI;

            // CFO-invariant Gardner timing error detector: derotate endpoints to mid-symbol.
            const auto s_mid = at(mid_n_, mid_frac_);
            const float half_step = 0.5f * phase_step_;
            const std::complex<float> rot{cosf(half_step), sinf(half_step)};
            const auto s_prev_m = prev_iq_ * rot;
            const auto s_curr_m = c * std::conj(rot);
            const float ted = (s_mid.real() * (s_curr_m.real() - s_prev_m.real()) +
                               s_mid.imag() * (s_curr_m.imag() - s_prev_m.imag())) /
                              (burst_pwr_ + 1e-6f);
            t_adj = -TED_GAIN * ted;
            if (t_adj > TED_MAX_ADJ)
                t_adj = TED_MAX_ADJ;
            else if (t_adj < -TED_MAX_ADJ)
                t_adj = -TED_MAX_ADJ;
        }

        prev_iq_ = c;
        prev_phase_ = ph;
        prev_n_ = next_n_;
        prev_frac_ = next_frac_;

        const float step = SPS + t_adj;
        const float mid_off = prev_frac_ + 0.5f * step;
        const uint32_t m_adv = static_cast<uint32_t>(mid_off);
        mid_n_ = prev_n_ + m_adv;
        mid_frac_ = mid_off - static_cast<float>(m_adv);

        const float next_off = prev_frac_ + step;
        const uint32_t n_adv = static_cast<uint32_t>(next_off);
        next_n_ = prev_n_ + n_adv;
        next_frac_ = next_off - static_cast<float>(n_adv);

        for (int i = 2; i >= 0; i--) {
            if (!burst_.bit((bits >> i) & 1, qual)) {
                state_ = State::Search;
                corr_[0] = corr_[1] = corr_[2] = 0.0f;
                return;
            }
        }
    }
}

}  // namespace vdl2
