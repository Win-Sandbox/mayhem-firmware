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

#ifndef __UAT_FRAME_H__
#define __UAT_FRAME_H__

#include <cstddef>
#include <cstdint>

namespace ui::external_app::uat_rx::frame {

struct AdsbInfo {
    uint8_t payload_type{0};  // 0 = basic, 1..6 = long
    uint8_t addr_qual{0};     // 0=ADS-B ICAO, 2=TIS-B ICAO, 3=TIS-B Track, 4=Surface, 5=Fixed, 6=ADS-R
    uint32_t icao{0};

    bool has_position{false};
    int32_t lat_e5{0};  // degrees * 1e5 (signed)
    int32_t lon_e5{0};  // degrees * 1e5 (signed)

    bool has_altitude{false};
    bool alt_is_geo{false};
    int32_t altitude_ft{0};

    uint8_t nic{0};
    uint8_t air_ground{0};  // 0=airborne subsonic, 1=airborne supersonic, 2=ground, 3=reserved

    bool has_velocity{false};
    uint16_t ground_speed_kt{0};
    uint16_t track_deg{0};

    bool has_vrate{false};
    bool vrate_is_geo{false};
    int32_t vrate_fpm{0};

    bool has_mode_status{false};
    bool is_callsign{false};  // true = callsign, false = Mode-A squawk
    uint8_t emitter_cat{0};
    uint8_t emergency{0};
    uint8_t uat_version{0};
    uint8_t sil{0};
    uint8_t nacp{0};
    char callsign[9]{};  // 8 chars + NUL
};

struct UplinkInfo {
    bool has_position{false};
    int32_t lat_e5{0};  // degrees * 1e5
    int32_t lon_e5{0};  // degrees * 1e5
    bool pos_valid{false};
    bool utc_coupled{false};
    uint8_t slot_id{0};
    uint8_t tisb_site_id{0};

    bool has_fisb{false};
    uint16_t product_id{0};
    char product_name[12]{};
    char text[96]{};  // decoded ASCII/DLAC text snippet
};

bool parse_adsb(const uint8_t* data, size_t len, AdsbInfo& out);
bool parse_uplink(const uint8_t* data, size_t len, UplinkInfo& out);

// Helper: decode DLAC 6-bit packed bytes (3 bytes -> 4 chars) into ASCII buffer.
size_t decode_dlac(const uint8_t* src, size_t src_len, char* dst, size_t dst_max);

const char* addr_qual_name(uint8_t q);
const char* emitter_cat_name(uint8_t cat);
const char* emergency_name(uint8_t emg);

}  // namespace ui::external_app::uat_rx::frame

#endif /*__UAT_FRAME_H__*/
