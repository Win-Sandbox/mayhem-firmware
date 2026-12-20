/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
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

#ifndef __ADSB_FRAME_H__
#define __ADSB_FRAME_H__

#include <cstring>
#include <string>
#include <cstdint>

namespace adsb {

inline constexpr uint8_t adsb_preamble[16] = {1, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0};
inline constexpr char icao_id_lut[65] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";
inline constexpr uint32_t kModeSCrcPoly = 0xFFF409U;
inline constexpr uint32_t kModeSCrcNibbleLut[16] = {
    0x000000U, 0xFFF409U, 0x001C1BU, 0xFFE812U,
    0x003836U, 0xFFCC3FU, 0x00242DU, 0xFFD024U,
    0x00706CU, 0xFF8465U, 0x006C77U, 0xFF987EU,
    0x00485AU, 0xFFBC53U, 0x005441U, 0xFFA048U};

class ADSBFrame {
   public:
    uint8_t get_DF() const {
        return raw_data[0] >> 3;
    }

    uint8_t get_cf() const {
        return raw_data[0] & 0x07U;
    }

    bool is_long() const {
        return (raw_data[0] & 0x80U) != 0U;
    }

    uint8_t get_msg_type() const {
        return raw_data[4] >> 3;
    }

    uint8_t get_msg_sub() const {
        return raw_data[4] & 0x07U;
    }

    uint8_t get_emitter_category() const {
        return raw_data[4] & 0x07U;
    }

    uint8_t get_op_version() const {
        return (raw_data[9] >> 5) & 0x07U;
    }

    uint8_t get_nacp_value() const {
        return raw_data[9] & 0x0FU;
    }

    uint8_t get_gva_value() const {
        return (raw_data[10] >> 6) & 0x03U;  // ME bits 49-50
    }

    uint8_t get_sil_value() const {
        return (raw_data[10] >> 4) & 0x03U;  // ME bits 51-52
    }

    uint8_t get_sil_supp() const {
        return (raw_data[10] >> 1) & 0x01U;  // ME bit 55
    }

    uint32_t get_ICAO_address() const {
        return (static_cast<uint32_t>(raw_data[1]) << 16) |
               (static_cast<uint32_t>(raw_data[2]) << 8) |
               static_cast<uint32_t>(raw_data[3]);
    }

    void set_rx_timestamp(uint32_t timestamp) {
        rx_timestamp = timestamp;
    }

    uint32_t get_rx_timestamp() const {
        return rx_timestamp;
    }

    uint8_t get_length() const {
        return index;
    }

    void clear() {
        index = 0;
        memset(raw_data, 0, sizeof(raw_data));
    }

    void push_byte(uint8_t byte) {
        if (index >= sizeof(raw_data))
            return;

        raw_data[index++] = byte;
    }

    uint8_t* get_raw_data() const {
        return const_cast<uint8_t*>(raw_data);
    }

    void make_CRC() {
        const uint32_t computed_CRC = compute_CRC();
        const uint8_t crc_pos = is_long() ? 11U : 4U;

        // Insert CRC in frame
        raw_data[crc_pos] = static_cast<uint8_t>((computed_CRC >> 16) & 0xFFU);
        raw_data[crc_pos + 1] = static_cast<uint8_t>((computed_CRC >> 8) & 0xFFU);
        raw_data[crc_pos + 2] = static_cast<uint8_t>(computed_CRC & 0xFFU);
        index = crc_pos + 3U;
    }

    uint32_t check_CRC() const {
        const uint8_t required_len = is_long() ? 14U : 7U;
        if (index < required_len)
            return 0xFFFFFFFFU;

        const uint32_t computed_CRC = compute_CRC();
        const uint8_t crc_pos = is_long() ? 11U : 4U;

        const uint32_t received_CRC = (static_cast<uint32_t>(raw_data[crc_pos]) << 16) |
                                      (static_cast<uint32_t>(raw_data[crc_pos + 1]) << 8) |
                                      static_cast<uint32_t>(raw_data[crc_pos + 2]);

        return (received_CRC ^ computed_CRC) & 0xFFFFFFU;
    }

    // Attempts to correct a single-bit error in a 112-bit DF17/DF18 frame
    // using the Mode-S CRC-24 syndrome. Returns true if corrected and verified.
    bool fix_single_bit_errors() {
        if (!is_long() || index < 14U)
            return false;

        const uint32_t syndrome = check_CRC();
        if (syndrome == 0U || syndrome == 0xFFFFFFFFU)
            return false;

        // Walk bit positions from LSB of frame (bit 111) back to bit 1.
        // Do not flip bit 0 because it defines long (112-bit) vs short (56-bit) format.
        // Syndrome of a single-bit flip at bit b is x^(111 - b) mod G(x).
        uint32_t s = 1U;
        for (int b = 111; b >= 1; --b) {
            if (s == syndrome) {
                raw_data[b >> 3] ^= static_cast<uint8_t>(0x80U >> (b & 7));
                if (check_CRC() == 0U)
                    return true;
                // Restore on unexpected verification failure
                raw_data[b >> 3] ^= static_cast<uint8_t>(0x80U >> (b & 7));
                return false;
            }
            s = (s & 0x800000U) ? (((s << 1) ^ kModeSCrcPoly) & 0xFFFFFFU) : (s << 1);
        }

        return false;
    }

    bool empty() const {
        return index == 0;
    }

   private:
    alignas(4) uint8_t index{0};
    alignas(4) uint8_t raw_data[14]{};  // 112 bits at most
    uint32_t rx_timestamp{};

    uint32_t compute_CRC() const {
        const uint8_t data_len = is_long() ? 11U : 4U;
        uint32_t crc = 0U;

        for (uint8_t i = 0; i < data_len; ++i) {
            crc ^= static_cast<uint32_t>(raw_data[i]) << 16;
            crc = ((crc << 4) ^ kModeSCrcNibbleLut[(crc >> 20) & 0x0FU]) & 0xFFFFFFU;
            crc = ((crc << 4) ^ kModeSCrcNibbleLut[(crc >> 20) & 0x0FU]) & 0xFFFFFFU;
        }

        return crc;
    }
};

} /* namespace adsb */

#endif /*__ADSB_FRAME_H__*/
