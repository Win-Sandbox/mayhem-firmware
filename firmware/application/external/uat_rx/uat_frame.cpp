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

#include "uat_frame.hpp"

#include <cmath>
#include <cstring>

namespace uat::frame {

namespace {

// Convert 23-bit signed UAT latitude (LSB = 360 / 2^24 deg) to deg * 1e5 using integer math.
// 360 * 100000 / 16777216 = 36000000 / 16777216 = 562500 / 262144 = 140625 / 65536.
int32_t decode_lat_e5(uint32_t raw23) {
    int32_t s = static_cast<int32_t>(raw23 & 0x7FFFFFu);
    if (s & 0x400000) {
        s -= 0x800000;
    }
    const int64_t num = static_cast<int64_t>(s) * 140625LL;
    return static_cast<int32_t>((num >= 0 ? num + 32768LL : num - 32768LL) / 65536LL);
}

// Convert 24-bit signed UAT longitude (LSB = 360 / 2^24 deg) to deg * 1e5 using integer math.
int32_t decode_lon_e5(uint32_t raw24) {
    int32_t s = static_cast<int32_t>(raw24 & 0xFFFFFFu);
    if (s & 0x800000) {
        s -= 0x1000000;
    }
    const int64_t num = static_cast<int64_t>(s) * 140625LL;
    return static_cast<int32_t>((num >= 0 ? num + 32768LL : num - 32768LL) / 65536LL);
}

char base40_char(uint16_t v) {
    if (v < 10) return static_cast<char>('0' + v);
    if (v < 36) return static_cast<char>('A' + (v - 10));
    return ' ';
}

void copy_str(char* dst, size_t dst_size, const char* src) {
    if (dst_size == 0) return;
    size_t i = 0;
    while (i + 1 < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

bool starts_with(const char* s, const char* prefix) {
    while (*prefix != '\0') {
        if (*s != *prefix) return false;
        ++s;
        ++prefix;
    }
    return true;
}

bool contains(const char* s, const char* sub) {
    const size_t slen = std::strlen(s);
    const size_t sublen = std::strlen(sub);
    if (sublen == 0 || sublen > slen) return false;
    for (size_t i = 0; i + sublen <= slen; ++i) {
        if (std::memcmp(s + i, sub, sublen) == 0) return true;
    }
    return false;
}

const char* fisb_product_name(uint16_t pid, const char* text) {
    switch (pid) {
        case 8:
            return "NOTAM/TFR";
        case 11:
            return "AIRMET";
        case 12:
            return "SIGMET";
        case 13:
            return "SUA";
        case 14:
            return "WINDS";
        case 15:
            return "G-AIRMET";
        case 16:
            return "METAR";
        case 17:
            return "TAF";
        case 18:
            return "PIREP";
        case 63:
            return "NEXRAD-R";
        case 64:
            return "NEXRAD-C";
        case 413:
            if (text) {
                if (starts_with(text, "METAR") || contains(text, "METAR")) return "METAR";
                if (starts_with(text, "SPECI") || contains(text, "SPECI")) return "METAR";
                if (starts_with(text, "TAF") || contains(text, "TAF")) return "TAF";
                if (contains(text, "PIREP") || contains(text, " UA ")) return "PIREP";
                if (contains(text, "SIGMET")) return "SIGMET";
                if (contains(text, "AIRMET")) return "AIRMET";
                if (contains(text, "NOTAM")) return "NOTAM";
                if (contains(text, "TFR")) return "TFR";
            }
            return "TEXT";
        default:
            return "FIS-B";
    }
}

char dlac_char(uint8_t c) {
    if (c >= 1 && c <= 26) return static_cast<char>('A' + (c - 1));
    if (c == 0x1E || c == 0x1B || c == 0x1C || c == 0x1D || c == 0x1F) return ' ';
    if (c >= 0x20 && c <= 0x3F) return static_cast<char>(c);
    return '\0';
}

}  // namespace

size_t decode_dlac(const uint8_t* src, size_t src_len, char* dst, size_t dst_max) {
    if (dst_max == 0) return 0;
    size_t out = 0;
    size_t i = 0;
    while (i < src_len && out + 1 < dst_max) {
        const uint8_t b0 = src[i];
        const uint8_t b1 = (i + 1 < src_len) ? src[i + 1] : 0;
        const uint8_t b2 = (i + 2 < src_len) ? src[i + 2] : 0;
        const uint8_t vals[4] = {
            static_cast<uint8_t>((b0 >> 2) & 0x3Fu),
            static_cast<uint8_t>(((b0 & 0x03u) << 4) | ((b1 >> 4) & 0x0Fu)),
            static_cast<uint8_t>(((b1 & 0x0Fu) << 2) | ((b2 >> 6) & 0x03u)),
            static_cast<uint8_t>(b2 & 0x3Fu),
        };
        const size_t nvals = (i + 2 < src_len) ? 4u : ((i + 1 < src_len) ? 3u : 1u);
        for (size_t k = 0; k < nvals && out + 1 < dst_max; ++k) {
            const char ch = dlac_char(vals[k]);
            if (ch == '\0') continue;
            // Collapse consecutive spaces for compact display.
            if (ch == ' ' && (out == 0 || dst[out - 1] == ' ')) continue;
            dst[out++] = ch;
        }
        i += 3;
    }
    while (out > 0 && dst[out - 1] == ' ') --out;
    dst[out] = '\0';
    return out;
}

bool parse_adsb(const uint8_t* b, size_t len, AdsbInfo& out) {
    out = AdsbInfo{};
    if (!b || len < 18) return false;

    out.payload_type = static_cast<uint8_t>((b[0] >> 3) & 0x1Fu);
    out.addr_qual = static_cast<uint8_t>(b[0] & 0x07u);
    out.icao = (static_cast<uint32_t>(b[1]) << 16) |
               (static_cast<uint32_t>(b[2]) << 8) |
               static_cast<uint32_t>(b[3]);

    // Full uncompressed WGS-84 latitude (23 bits) and longitude (24 bits).
    const uint32_t raw_lat = (static_cast<uint32_t>(b[4]) << 15) |
                             (static_cast<uint32_t>(b[5]) << 7) |
                             (static_cast<uint32_t>(b[6]) >> 1);
    const uint32_t raw_lon = ((static_cast<uint32_t>(b[6]) & 0x01u) << 23) |
                             (static_cast<uint32_t>(b[7]) << 15) |
                             (static_cast<uint32_t>(b[8]) << 7) |
                             (static_cast<uint32_t>(b[9]) >> 1);
    if (raw_lat != 0 || raw_lon != 0) {
        out.has_position = true;
        out.lat_e5 = decode_lat_e5(raw_lat);
        out.lon_e5 = decode_lon_e5(raw_lon);
    }

    // Altitude type (bit 79) + 12-bit altitude (bits 80..91).
    out.alt_is_geo = (b[9] & 0x01u) != 0;
    const uint16_t raw_alt = static_cast<uint16_t>(
        (static_cast<uint16_t>(b[10]) << 4) | (static_cast<uint16_t>(b[11]) >> 4));
    if (raw_alt != 0) {
        out.has_altitude = true;
        out.altitude_ft = static_cast<int32_t>(raw_alt - 1) * 25 - 1000;
    }

    out.nic = static_cast<uint8_t>(b[11] & 0x0Fu);
    out.air_ground = static_cast<uint8_t>((b[12] >> 6) & 0x03u);

    // Velocity decoding (bits 99..120).
    if (out.air_ground == 0 || out.air_ground == 1) {
        const bool ew_west = (b[12] & 0x10u) != 0;
        const uint16_t ew_raw = static_cast<uint16_t>(
            ((static_cast<uint16_t>(b[12]) & 0x0Fu) << 6) | (static_cast<uint16_t>(b[13]) >> 2));
        const bool ns_south = (b[13] & 0x02u) != 0;
        const uint16_t ns_raw = static_cast<uint16_t>(
            ((static_cast<uint16_t>(b[13]) & 0x01u) << 9) |
            (static_cast<uint16_t>(b[14]) << 1) |
            (static_cast<uint16_t>(b[15]) >> 7));
        if (ew_raw != 0 && ns_raw != 0) {
            const float scale = (out.air_ground == 1) ? 4.0f : 1.0f;
            float ve = static_cast<float>(ew_raw - 1) * scale;
            float vn = static_cast<float>(ns_raw - 1) * scale;
            if (ew_west) ve = -ve;
            if (ns_south) vn = -vn;
            out.has_velocity = true;
            out.ground_speed_kt = static_cast<uint16_t>(std::sqrt(ve * ve + vn * vn) + 0.5f);
            float trk = std::atan2(ve, vn) * (180.0f / 3.14159265f);
            if (trk < 0.0f) trk += 360.0f;
            out.track_deg = static_cast<uint16_t>(trk + 0.5f) % 360u;
        }
    } else if (out.air_ground == 2) {
        const uint16_t gs_raw = static_cast<uint16_t>(
            ((static_cast<uint16_t>(b[12]) & 0x0Fu) << 6) | (static_cast<uint16_t>(b[13]) >> 2));
        const uint16_t trk_raw = static_cast<uint16_t>(
            ((static_cast<uint16_t>(b[14]) & 0xFFu) << 1) | (static_cast<uint16_t>(b[15]) >> 7));
        if (gs_raw != 0) {
            out.has_velocity = true;
            out.ground_speed_kt = static_cast<uint16_t>(gs_raw - 1);
            out.track_deg = static_cast<uint16_t>((static_cast<uint32_t>(trk_raw) * 360u) / 512u);
        }
    }

    // Vertical rate (bits 121..131).
    out.vrate_is_geo = (b[15] & 0x40u) != 0;
    const bool vrate_down = (b[15] & 0x20u) != 0;
    const uint16_t vr_raw = static_cast<uint16_t>(
        ((static_cast<uint16_t>(b[15]) & 0x1Fu) << 4) | (static_cast<uint16_t>(b[16]) >> 4));
    if (vr_raw != 0) {
        out.has_vrate = true;
        const int32_t mag = static_cast<int32_t>(vr_raw - 1) * 64;
        out.vrate_fpm = vrate_down ? -mag : mag;
    }

    // Mode Status (bytes 17..28 for Long ADS-B payload types 1 and 3).
    if (len >= 34 && (out.payload_type == 1 || out.payload_type == 3)) {
        out.has_mode_status = true;
        const uint16_t w0 = static_cast<uint16_t>((static_cast<uint16_t>(b[17]) << 8) | b[18]);
        const uint16_t w1 = static_cast<uint16_t>((static_cast<uint16_t>(b[19]) << 8) | b[20]);
        const uint16_t w2 = static_cast<uint16_t>((static_cast<uint16_t>(b[21]) << 8) | b[22]);
        out.emitter_cat = static_cast<uint8_t>(w0 / 1600u);
        out.callsign[0] = base40_char((w0 / 40u) % 40u);
        out.callsign[1] = base40_char(w0 % 40u);
        out.callsign[2] = base40_char(w1 / 1600u);
        out.callsign[3] = base40_char((w1 / 40u) % 40u);
        out.callsign[4] = base40_char(w1 % 40u);
        out.callsign[5] = base40_char(w2 / 1600u);
        out.callsign[6] = base40_char((w2 / 40u) % 40u);
        out.callsign[7] = base40_char(w2 % 40u);
        out.callsign[8] = '\0';
        for (int i = 7; i >= 0 && out.callsign[i] == ' '; --i) {
            out.callsign[i] = '\0';
        }

        out.is_callsign = (b[23] & 0x40u) != 0;
        out.emergency = static_cast<uint8_t>((b[23] >> 3) & 0x07u);
        out.uat_version = static_cast<uint8_t>(b[23] & 0x07u);
        out.sil = static_cast<uint8_t>((b[24] >> 6) & 0x03u);
        out.nacp = static_cast<uint8_t>(b[24] & 0x0Fu);
    }

    return true;
}

bool parse_uplink(const uint8_t* b, size_t len, UplinkInfo& out) {
    out = UplinkInfo{};
    if (!b || len < 8) return false;

    const uint32_t raw_lat = (static_cast<uint32_t>(b[0]) << 15) |
                             (static_cast<uint32_t>(b[1]) << 7) |
                             (static_cast<uint32_t>(b[2]) >> 1);
    const uint32_t raw_lon = (static_cast<uint32_t>(b[3]) << 16) |
                             (static_cast<uint32_t>(b[4]) << 8) |
                             static_cast<uint32_t>(b[5]);
    out.lat_e5 = decode_lat_e5(raw_lat);
    out.lon_e5 = decode_lon_e5(raw_lon);
    out.pos_valid = (b[6] & 0x80u) != 0;
    out.has_position = out.pos_valid || raw_lat != 0 || raw_lon != 0;
    out.utc_coupled = (b[6] & 0x40u) != 0;
    out.slot_id = static_cast<uint8_t>(b[6] & 0x1Fu);
    out.tisb_site_id = static_cast<uint8_t>((b[7] >> 4) & 0x0Fu);

    // Scan Information Frames starting at byte 8.
    size_t pos = 8;
    while (pos + 2 <= len) {
        const uint16_t info_len = static_cast<uint16_t>(
            (static_cast<uint16_t>(b[pos]) << 1) | (static_cast<uint16_t>(b[pos + 1]) >> 7));
        const uint8_t frame_type = static_cast<uint8_t>(b[pos + 1] & 0x0Fu);
        pos += 2;
        if (info_len == 0 || pos + info_len > len) {
            break;
        }
        if (frame_type == 0 && info_len >= 4) {
            const uint8_t* apdu = b + pos;
            const bool a_flag = (apdu[0] & 0x80u) != 0;
            const bool g_flag = (apdu[0] & 0x40u) != 0;
            const bool p_flag = (apdu[0] & 0x20u) != 0;
            const bool s_flag = (apdu[0] & 0x10u) != 0;
            const uint16_t pid = static_cast<uint16_t>(
                ((static_cast<uint16_t>(apdu[0]) & 0x0Fu) << 7) |
                (static_cast<uint16_t>(apdu[1]) >> 1));
            const bool ext_flag = (apdu[1] & 0x01u) != 0;

            size_t hdr = 2;
            if (ext_flag && hdr < info_len) ++hdr;
            if (s_flag && hdr + 2 <= info_len) hdr += 2;
            if (g_flag && hdr + 3 <= info_len) hdr += 3;
            if (p_flag && hdr + 2 <= info_len) hdr += 2;
            if (a_flag && hdr + 1 <= info_len) hdr += 1;
            // Time option byte (t_opt) + MM/DD/HH/MM bytes: in simplified FIS-B APDU header,
            // skip 2-byte timestamp if bytes remain.
            if (hdr + 2 <= info_len) {
                const uint8_t t_opt = static_cast<uint8_t>((apdu[hdr] >> 6) & 0x03u);
                hdr += 2 + ((t_opt & 0x01u) ? 1u : 0u) + ((t_opt & 0x02u) ? 1u : 0u);
            }

            out.has_fisb = true;
            out.product_id = pid;
            if (hdr < info_len) {
                decode_dlac(apdu + hdr, info_len - hdr, out.text, sizeof(out.text));
            }
            copy_str(out.product_name, sizeof(out.product_name), fisb_product_name(pid, out.text));
            break;
        }
        pos += info_len;
    }

    return true;
}

const char* addr_qual_name(uint8_t q) {
    static constexpr const char* kNames[8] = {
        "ADS-B ICAO", "Self", "TIS-B ICAO", "TIS-B Trk",
        "Surface", "Fixed Bcn", "ADS-R", "Reserved"};
    return kNames[q & 7u];
}

const char* emitter_cat_name(uint8_t cat) {
    switch (cat) {
        case 1:
            return "Light";
        case 2:
            return "Small";
        case 3:
            return "Large";
        case 4:
            return "HighVtx";
        case 5:
            return "Heavy";
        case 6:
            return "HiPerf";
        case 7:
            return "Rotor";
        case 9:
            return "Glider";
        case 10:
            return "LTA";
        case 14:
            return "UAV";
        case 18:
            return "SvcVeh";
        default:
            return "Unk";
    }
}

const char* emergency_name(uint8_t emg) {
    static constexpr const char* kEmg[8] = {
        "None", "General", "Medical", "MinFuel",
        "NoComm", "Unlawful", "Downed", "Rsvd"};
    return kEmg[emg & 7u];
}

}  // namespace uat::frame
