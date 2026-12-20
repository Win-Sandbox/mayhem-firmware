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

#include "dsp_goertzel.hpp"

#include "complex.hpp"
#include "sine_table.hpp"

namespace dsp {

GoertzelDetector::GoertzelDetector(
    const float frequency,
    const uint32_t sample_rate) {
    // 2 * cos(2 * pi * f / fs) = 2 * sin(2 * pi * f / fs + pi / 2)
    coefficient = 2.0f * sin_f32((2.0f * pi * frequency / static_cast<float>(sample_rate)) + (pi * 0.5f));
}

float GoertzelDetector::execute(
    const buffer_s16_t& src) {
    const size_t count = src.count;
    float s0 = 0.0f;
    float s1 = 0.0f;
    float s2 = 0.0f;

    for (size_t i = 0; i < count; i++) {
        s2 = s1;
        s1 = s0;
        s0 = static_cast<float>(src.p[i]) + coefficient * s1 - s2;
    }

    s[0] = s0;
    s[1] = s1;
    s[2] = s2;

    const float power = s0 * s0 + s1 * s1 - s0 * s1 * coefficient;
    return (power > 0.0f) ? __builtin_sqrtf(power) : 0.0f;
}

} /* namespace dsp */
