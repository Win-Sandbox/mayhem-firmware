/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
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

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "encoders.hpp"

using namespace portapack;

namespace encoders {

size_t make_bitstream(std::string& fragments) {
    uint8_t byte = 0;
    size_t bitstream_length = 0;
    uint8_t* bitstream = shared_memory.bb_data.data;
    constexpr size_t max_bits = sizeof(shared_memory.bb_data.data) * 8;

    for (auto c : fragments) {
        if (bitstream_length >= max_bits)
            break;

        byte <<= 1;
        if (c != '0')
            byte |= 1;

        if ((bitstream_length & 7) == 7)
            bitstream[bitstream_length >> 3] = byte;

        bitstream_length++;
    }

    // Finish last byte if needed
    size_t padding = 8 - (bitstream_length & 7);
    if (padding != 8 && (bitstream_length >> 3) < sizeof(shared_memory.bb_data.data)) {
        byte <<= padding;
        bitstream[(bitstream_length + padding - 1) >> 3] = byte;
        padding++;
    }

    return bitstream_length;
}

void bitstream_append(size_t& bitstream_length, uint32_t bit_count, uint32_t bits) {
    if (bit_count == 0 || bit_count > 32)
        return;

    constexpr size_t max_bytes = sizeof(shared_memory.bb_data.data);
    constexpr size_t max_bits = max_bytes * 8;
    if (bitstream_length >= max_bits)
        return;

    uint8_t* bitstream = shared_memory.bb_data.data;
    uint32_t bit_mask = 1U << (bit_count - 1);
    uint32_t bit_index;
    uint8_t byte = 0;

    if (bitstream_length & 7)
        byte = bitstream[bitstream_length >> 3];

    bit_index = 7 - (bitstream_length & 7);

    for (size_t i = 0; i < bit_count && bitstream_length < max_bits; i++) {
        if (bits & bit_mask)
            byte |= (1U << bit_index);

        if (!bit_index) {
            bitstream[bitstream_length >> 3] = byte;
            byte = 0;
        }

        bit_index = (bit_index - 1) & 7;
        bits <<= 1;

        bitstream_length++;
    }

    if ((bitstream_length & 7) && (bitstream_length >> 3) < max_bytes)
        bitstream[bitstream_length >> 3] = byte;
}

} /* namespace encoders */
