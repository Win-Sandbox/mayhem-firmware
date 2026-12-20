/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#include "dsp_demodulate.hpp"

#include "complex.hpp"
#include "utility_m4.hpp"
#include "dsp_hilbert.hpp"
#include "dsp_modulate.hpp"

#include <cmath>
#include <hal.h>

namespace dsp {
namespace demodulate {

buffer_f32_t AM::execute(
    const buffer_c16_t& src,
    const buffer_f32_t& dst) {
    const void* src_p = src.p;
    size_t remaining = src.count;
    auto dst_p = dst.p;
    while (remaining >= 2) {
        const uint32_t sample0 = *__SIMD32(src_p)++;
        const uint32_t sample1 = *__SIMD32(src_p)++;
        const uint32_t mag_sq0 = __SMUAD(sample0, sample0);
        const uint32_t mag_sq1 = __SMUAD(sample1, sample1);
        *(dst_p++) = __builtin_sqrtf(mag_sq0) * k;
        *(dst_p++) = __builtin_sqrtf(mag_sq1) * k;
        remaining -= 2;
    }
    if (remaining) {
        const uint32_t sample0 = *__SIMD32(src_p)++;
        const uint32_t mag_sq0 = __SMUAD(sample0, sample0);
        *(dst_p++) = __builtin_sqrtf(mag_sq0) * k;
    }

    return {dst.p, src.count, src.sampling_rate};
}

buffer_f32_t SSB::execute(
    const buffer_c16_t& src,
    const buffer_f32_t& dst) {
    const complex16_t* src_p = src.p;
    const auto src_end = &src.p[src.count];
    auto dst_p = dst.p;
    while (src_p + 3 < src_end) {
        *(dst_p++) = (src_p++)->real() * k;
        *(dst_p++) = (src_p++)->real() * k;
        *(dst_p++) = (src_p++)->real() * k;
        *(dst_p++) = (src_p++)->real() * k;
    }
    while (src_p < src_end) {
        *(dst_p++) = (src_p++)->real() * k;
    }

    return {dst.p, src.count, src.sampling_rate};
}

static inline float atan_unit_minimax(const float z) {
    // Degree-9 Chebyshev minimax odd polynomial on [-1, 1]; max error < 2e-5 rad (0.0011 deg).
    const float z2 = z * z;
    return z * (0.99996480f + z2 * (-0.33154462f + z2 * (0.18446356f + z2 * (-0.09075202f + z2 * 0.02328601f))));
}

static inline float angle_precise(const complex32_t t) {
    // Full 4-quadrant atan2 approximation over [-pi, +pi] using a single vdiv.f32
    // and FMA polynomial (~98.8 dB WFM SINAD, exact 0 at (0,0), continuous across octants).
    const float re = static_cast<float>(t.real());
    const float im = static_cast<float>(t.imag());
    const float ax = std::fabs(re);
    const float ay = std::fabs(im);
    if (ax == 0.0f && ay == 0.0f) {
        return 0.0f;
    }
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kHalfPi = 1.57079632679489661923f;
    if (ay <= ax) {
        float angle = atan_unit_minimax(im / re);
        if (re < 0.0f) {
            angle += (im < 0.0f) ? -kPi : kPi;
        }
        return angle;
    }
    return ((im < 0.0f) ? -kHalfPi : kHalfPi) - atan_unit_minimax(re / im);
}

buffer_f32_t SSB_FM::execute(    // Added to handle AMFM (WFAX, HF weather map )
    const buffer_c16_t& src,     // input arg , pointer Complex c16 i,q buffer.
    const buffer_f32_t& dst) {   // input arg , pointer f32 buffer audio demodulated
    complex16_t* src_p = src.p;  // removed const ; init src_p pointer with the mem address pointed by src.p.
    const auto src_end = &src.p[src.count];
    auto dst_p = dst.p;
    float mag_sq_lpf_norm;

    while (src_p + 3 < src_end) {
        // FM APT audio tone demod: real part (USB-differentiator)  and AM tone demodulation + lpf (to remove the subcarrier.)
        real_to_complex.execute((src_p++)->real(), mag_sq_lpf_norm);
        *(dst_p++) = mag_sq_lpf_norm;  // already normalized/32.768f and clipped to +1.0f for the wav file.

        real_to_complex.execute((src_p++)->real(), mag_sq_lpf_norm);
        *(dst_p++) = mag_sq_lpf_norm;

        real_to_complex.execute((src_p++)->real(), mag_sq_lpf_norm);
        *(dst_p++) = mag_sq_lpf_norm;

        real_to_complex.execute((src_p++)->real(), mag_sq_lpf_norm);
        *(dst_p++) = mag_sq_lpf_norm;
    }
    while (src_p < src_end) {
        real_to_complex.execute((src_p++)->real(), mag_sq_lpf_norm);
        *(dst_p++) = mag_sq_lpf_norm;
    }

    return {dst.p, src.count, src.sampling_rate};
}

buffer_f32_t FM::execute(
    const buffer_c16_t& src,
    const buffer_f32_t& dst) {
    auto z = z_;

    const void* src_p = src.p;
    size_t remaining = src.count;
    auto dst_p = dst.p;
    while (remaining >= 2) {
        const auto s0 = *__SIMD32(src_p)++;
        const auto s1 = *__SIMD32(src_p)++;
        const auto t0 = multiply_conjugate_s16_s32(s0, z);
        const auto t1 = multiply_conjugate_s16_s32(s1, s0);
        z = s1;
        *(dst_p++) = angle_precise(t0) * kf;
        *(dst_p++) = angle_precise(t1) * kf;
        remaining -= 2;
    }
    if (remaining) {
        const auto s0 = *__SIMD32(src_p)++;
        const auto t0 = multiply_conjugate_s16_s32(s0, z);
        z = s0;
        *(dst_p++) = angle_precise(t0) * kf;
    }
    z_ = z;

    return {dst.p, src.count, src.sampling_rate};
}

buffer_s16_t FM::execute(
    const buffer_c16_t& src,
    const buffer_s16_t& dst) {
    auto z = z_;

    const void* src_p = src.p;
    size_t remaining = src.count;
    void* dst_p = dst.p;
    while (remaining >= 2) {
        const auto s0 = *__SIMD32(src_p)++;
        const auto s1 = *__SIMD32(src_p)++;
        const auto t0 = multiply_conjugate_s16_s32(s0, z);
        const auto t1 = multiply_conjugate_s16_s32(s1, s0);
        z = s1;
        const int32_t theta0_int = angle_precise(t0) * ks16;
        const int32_t theta0_sat = __SSAT(theta0_int, 16);
        const int32_t theta1_int = angle_precise(t1) * ks16;
        const int32_t theta1_sat = __SSAT(theta1_int, 16);
        *__SIMD32(dst_p)++ = __PKHBT(
            theta0_sat,
            theta1_sat,
            16);
        remaining -= 2;
    }
    if (remaining) {
        const auto s0 = *__SIMD32(src_p)++;
        const auto t0 = multiply_conjugate_s16_s32(s0, z);
        z = s0;
        const int32_t theta0_int = angle_precise(t0) * ks16;
        *reinterpret_cast<int16_t*>(dst_p) = static_cast<int16_t>(__SSAT(theta0_int, 16));
    }
    z_ = z;

    return {dst.p, src.count, src.sampling_rate};
}

void FM::configure(const float sampling_rate, const float deviation_hz) {
    /*
     * angle: -pi to pi. output range: -32768 to 32767.
     * Maximum delta-theta (output of atan2) at maximum deviation frequency:
     * delta_theta_max = 2 * pi * deviation / sampling_rate
     */
    kf = sampling_rate / (2.0f * pi * deviation_hz);
    ks16 = 32767.0f * kf;
}

}  // namespace demodulate
}  // namespace dsp
