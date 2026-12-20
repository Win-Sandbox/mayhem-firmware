/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#include "adsb.hpp"
#include "sine_table.hpp"
#include "utility.hpp"

#include <cstdlib>
#include <math.h>

namespace adsb {

namespace {

// Gray-to-binary conversion for 9-bit Mode-C 500-ft altitude increment.
int32_t gray_to_bin9(uint16_t g) {
    uint16_t b = g;
    b ^= b >> 8;
    b ^= b >> 4;
    b ^= b >> 2;
    b ^= b >> 1;
    return static_cast<int32_t>(b);
}

// Decode 11-bit ICAO Annex 10 Gillham Gray-coded altitude:
// Bit layout (MSB..LSB): C1 A1 C2 A2 C4 A4 B1 B2 D2 B4 D4 (D1 assumed 0).
int32_t decode_gillham_11bit(uint16_t bits, bool& valid) {
    const uint8_t c1 = (bits >> 10) & 1U;
    const uint8_t a1 = (bits >> 9) & 1U;
    const uint8_t c2 = (bits >> 8) & 1U;
    const uint8_t a2 = (bits >> 7) & 1U;
    const uint8_t c4 = (bits >> 6) & 1U;
    const uint8_t a4 = (bits >> 5) & 1U;
    const uint8_t b1 = (bits >> 4) & 1U;
    const uint8_t b2 = (bits >> 3) & 1U;
    const uint8_t d2 = (bits >> 2) & 1U;
    const uint8_t b4 = (bits >> 1) & 1U;
    const uint8_t d4 = bits & 1U;

    const uint8_t c_code = static_cast<uint8_t>((c1 << 2) | (c2 << 1) | c4);
    int32_t n100 = 0;
    switch (c_code) {
        case 1:
            n100 = 1;
            break;
        case 3:
            n100 = 2;
            break;
        case 2:
            n100 = 3;
            break;
        case 6:
            n100 = 4;
            break;
        case 4:
            n100 = 5;
            break;
        default:
            // Illegal C-code (0, 5, 7)
            valid = false;
            return 0;
    }

    const uint16_t d = static_cast<uint16_t>((d2 << 1) | d4);  // D1 is 0 in AC12/AC13
    const uint16_t a = static_cast<uint16_t>((a1 << 2) | (a2 << 1) | a4);
    const uint16_t b = static_cast<uint16_t>((b1 << 2) | (b2 << 1) | b4);
    const int32_t n500 = gray_to_bin9(static_cast<uint16_t>((d << 6) | (a << 3) | b));

    if ((n500 & 1) != 0)
        n100 = 6 - n100;

    valid = true;
    return (n500 * 500) + (n100 * 100) - 1300;
}

int32_t decode_altitude_for_frame(const ADSBFrame& frame, bool& valid) {
    const uint8_t* raw_data = frame.get_raw_data();
    const uint8_t tc = frame.get_msg_type();
    const uint16_t raw12 = static_cast<uint16_t>((static_cast<uint16_t>(raw_data[5]) << 4) | (raw_data[6] >> 4));

    if (tc >= 5 && tc <= 8) {
        // Surface position frames carry no altitude.
        valid = false;
        return 0;
    }
    if (tc >= 20 && tc <= 22) {
        return decode_gnss_altitude(raw12, valid);
    }
    return decode_ac12_altitude(raw12, valid);
}

bool frame_time_newer(uint32_t t_a, uint32_t t_b) {
    return static_cast<int32_t>(t_a - t_b) >= 0;
}

}  // namespace

int32_t decode_ac12_altitude(uint16_t raw12, bool& valid) {
    if ((raw12 & 0x0010U) != 0U) {
        // Q-bit == 1: 25 ft resolution, offset -1000 ft.
        const int32_t n = static_cast<int32_t>(((raw12 >> 1) & 0x07F0U) | (raw12 & 0x000FU));
        valid = true;
        return (n * 25) - 1000;
    }

    // Q-bit == 0: 100 ft Gillham Gray code (remove Q-bit at position 4).
    const uint16_t g11 = static_cast<uint16_t>(((raw12 >> 1) & 0x07F0U) | (raw12 & 0x000FU));
    return decode_gillham_11bit(g11, valid);
}

int32_t decode_ac13_altitude(uint16_t raw13, bool& valid) {
    const bool m_bit = (raw13 & 0x0040U) != 0U;
    const bool q_bit = (raw13 & 0x0010U) != 0U;

    if (m_bit) {
        // Metric altitude not supported in baro ft field; avoid reporting bogus 0 ft.
        valid = false;
        return 0;
    }

    if (q_bit) {
        // Remove M (bit 6) and Q (bit 4) to form 11-bit integer.
        const int32_t n = static_cast<int32_t>(((raw13 >> 2) & 0x07E0U) | ((raw13 >> 1) & 0x0010U) | (raw13 & 0x000FU));
        valid = true;
        return (n * 25) - 1000;
    }

    // Remove M (bit 6) and Q (bit 4) to form 11-bit Gillham code.
    const uint16_t g11 = static_cast<uint16_t>(((raw13 >> 2) & 0x07E0U) | ((raw13 >> 1) & 0x0010U) | (raw13 & 0x000FU));
    return decode_gillham_11bit(g11, valid);
}

int32_t decode_gnss_altitude(uint16_t raw12, bool& valid) {
    if (raw12 == 0U) {
        valid = false;
        return 0;
    }
    valid = true;
    // TC 20-22 GNSS height in meters converted to feet (1 m = 3.28084 ft).
    return (static_cast<int32_t>(raw12) * 3281) / 1000;
}

uint16_t decode_squawk_code(const uint8_t* s) {
    uint16_t sqwk = static_cast<uint16_t>(((s[1] & 0x80U) >> 5) | ((s[0] & 0x02U) >> 0) | ((s[0] & 0x08U) >> 3));  // A
    sqwk = static_cast<uint16_t>(sqwk * 10U);
    sqwk = static_cast<uint16_t>(sqwk + (((s[1] & 0x02U) << 1) | ((s[1] & 0x08U) >> 2) | ((s[1] & 0x20U) >> 5)));  // B
    sqwk = static_cast<uint16_t>(sqwk * 10U);
    sqwk = static_cast<uint16_t>(sqwk + (((s[0] & 0x01U) << 2) | ((s[0] & 0x04U) >> 1) | ((s[0] & 0x10U) >> 4)));  // C
    sqwk = static_cast<uint16_t>(sqwk * 10U);
    sqwk = static_cast<uint16_t>(sqwk + (((s[1] & 0x01U) << 2) | ((s[1] & 0x04U) >> 1) | ((s[1] & 0x10U) >> 4)));  // D
    return sqwk;
}

void make_frame_adsb(ADSBFrame& frame, const uint32_t ICAO_address) {
    frame.clear();
    frame.push_byte((DF_ADSB << 3) | 5);  // DF=17 and CA=5 (level 2+, airborne)
    frame.push_byte(static_cast<uint8_t>((ICAO_address >> 16) & 0xFFU));
    frame.push_byte(static_cast<uint8_t>((ICAO_address >> 8) & 0xFFU));
    frame.push_byte(static_cast<uint8_t>(ICAO_address & 0xFFU));
}

void encode_frame_id(ADSBFrame& frame, const uint32_t ICAO_address, const std::string& callsign) {
    uint64_t callsign_coded = 0;

    make_frame_adsb(frame, ICAO_address);  // Header DF=17 (112 bits)
    frame.push_byte(TC_IDENT << 3);        // TC=4, EC=0

    // Translate and encode callsign (uppercase ASCII)
    for (uint32_t c = 0; c < 8; c++) {
        char ch = (c < callsign.size()) ? callsign[c] : ' ';
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));

        uint32_t s = 0;
        for (; s < 64; s++) {
            if (ch == icao_id_lut[s])
                break;
        }
        if (s == 64)
            s = 32;  // Space for invalid characters

        callsign_coded = (callsign_coded << 6) | s;
    }

    // Insert callsign in frame
    for (uint32_t c = 0; c < 6; c++)
        frame.push_byte(static_cast<uint8_t>((callsign_coded >> ((5 - c) * 8)) & 0xFFU));

    frame.make_CRC();
}

std::string decode_frame_id(ADSBFrame& frame) {
    std::string callsign{};
    const uint8_t* raw_data = frame.get_raw_data();
    uint64_t callsign_coded = 0;

    for (uint32_t c = 5; c < 11; c++) {
        callsign_coded = (callsign_coded << 8) | raw_data[c];
    }

    callsign.reserve(8);
    for (uint32_t c = 0; c < 8; c++) {
        callsign.push_back(icao_id_lut[(callsign_coded >> 42) & 0x3FU]);
        callsign_coded <<= 6;
    }

    return callsign;
}

void encode_frame_squawk(ADSBFrame& frame, const uint32_t ICAO_address, const uint16_t squawk) {
    // Clean Mode-S DF21 Comm-B identity reply:
    // FS=000 (no alert, no SPI, airborne), DR=00000, UM=000000, zeroed MB field,
    // and AP = CRC ^ ICAO_address.
    frame.clear();
    frame.push_byte(static_cast<uint8_t>(DF_EHS_SQUAWK << 3));  // DF=21, FS=0
    frame.push_byte(0x00);                                      // DR=0, UM[5:3]=0

    const uint16_t squawk_coded = static_cast<uint16_t>(
        ((squawk << 9) & 0x1000U) |  // C1
        ((squawk << 2) & 0x0800U) |  // A1
        ((squawk << 6) & 0x0400U) |  // C2
        ((squawk >> 1) & 0x0200U) |  // A2
        ((squawk << 3) & 0x0100U) |  // C4
        ((squawk >> 4) & 0x0080U) |  // A4
        ((squawk >> 1) & 0x0020U) |  // B1
        ((squawk << 4) & 0x0010U) |  // D1
        ((squawk >> 4) & 0x0008U) |  // B2
        ((squawk << 1) & 0x0004U) |  // D2
        ((squawk >> 7) & 0x0002U) |  // B4
        ((squawk >> 2) & 0x0001U));  // D4

    frame.push_byte(static_cast<uint8_t>((squawk_coded >> 8) & 0xFFU));
    frame.push_byte(static_cast<uint8_t>(squawk_coded & 0xFFU));

    // Zeroed MB (56 bits) — no bogus BDS 5,0 payload.
    for (uint8_t i = 0; i < 7; ++i)
        frame.push_byte(0x00);

    frame.make_CRC();

    // XOR parity field with ICAO_address to produce valid Mode-S AP field.
    uint8_t* raw = frame.get_raw_data();
    raw[11] ^= static_cast<uint8_t>((ICAO_address >> 16) & 0xFFU);
    raw[12] ^= static_cast<uint8_t>((ICAO_address >> 8) & 0xFFU);
    raw[13] ^= static_cast<uint8_t>(ICAO_address & 0xFFU);
}

float cpr_mod(float a, float b) {
    return a - (b * floorf(a / b));
}

int cpr_NL_approx(float lat) {
    if (lat < 0.0f)
        lat = -lat;  // Symmetry

    for (size_t c = 0; c < 58; c++) {
        if (lat < adsb_lat_lut[c])
            return 59 - static_cast<int>(c);
    }

    return 1;
}

int cpr_NL(float lat) {
    return cpr_NL_approx(lat);
}

int cpr_N(float lat, int is_odd) {
    int nl = cpr_NL(lat) - is_odd;

    if (nl < 1)
        nl = 1;

    return nl;
}

void encode_frame_pos(ADSBFrame& frame, const uint32_t ICAO_address, const int32_t altitude, const float latitude, const float longitude, const uint32_t time_parity) {
    make_frame_adsb(frame, ICAO_address);   // Header DF=17 (112 bits)
    frame.push_byte(TC_AIRBORNE_POS << 3);  // TC=11, SS=0, NICsb=0

    uint32_t altitude_coded = static_cast<uint32_t>((altitude + 1000) / 25);
    altitude_coded = ((altitude_coded & 0x7F0U) << 1) | 0x10U | (altitude_coded & 0x0FU);

    frame.push_byte(static_cast<uint8_t>(altitude_coded >> 4));

    const float delta_lat = 360.0f / ((4.0f * NZ) - static_cast<float>(time_parity));
    const float yz = floorf(CPR_MAX_VALUE * (cpr_mod(latitude, delta_lat) / delta_lat) + 0.5f);
    const float rlat = delta_lat * ((yz / CPR_MAX_VALUE) + floorf(latitude / delta_lat));

    const int nl_odd = cpr_NL(rlat) - static_cast<int>(time_parity);
    const float delta_lon = (nl_odd > 0) ? (360.0f / static_cast<float>(cpr_N(rlat, static_cast<int>(time_parity)))) : 360.0f;
    const float xz = floorf(CPR_MAX_VALUE * (cpr_mod(longitude, delta_lon) / delta_lon) + 0.5f);

    const uint32_t lat = static_cast<uint32_t>(cpr_mod(yz, CPR_MAX_VALUE)) & 0x1FFFFU;
    const uint32_t lon = static_cast<uint32_t>(cpr_mod(xz, CPR_MAX_VALUE)) & 0x1FFFFU;

    frame.push_byte(static_cast<uint8_t>(((altitude_coded << 4) & 0xF0U) | ((time_parity & 1U) << 2) | (lat >> 15)));
    frame.push_byte(static_cast<uint8_t>((lat >> 7) & 0xFFU));
    frame.push_byte(static_cast<uint8_t>(((lat << 1) & 0xFEU) | ((lon >> 16) & 0x01U)));
    frame.push_byte(static_cast<uint8_t>((lon >> 8) & 0xFFU));
    frame.push_byte(static_cast<uint8_t>(lon & 0xFFU));

    frame.make_CRC();
}

// Global CPR decoding (airborne TC 9-18/20-22 and surface TC 5-8)
adsb_pos decode_frame_pos(ADSBFrame& frame_even, ADSBFrame& frame_odd) {
    adsb_pos position{false, false, 0.0f, 0.0f, 0};

    const uint32_t time_even = frame_even.get_rx_timestamp();
    const uint32_t time_odd = frame_odd.get_rx_timestamp();
    const bool use_even = frame_time_newer(time_even, time_odd);

    const ADSBFrame& newest = use_even ? frame_even : frame_odd;
    const uint8_t tc = newest.get_msg_type();
    const bool is_surface = (tc >= 5 && tc <= 8);

    // Reject mixing airborne and surface CPR frames in one pair.
    const bool even_surface = (frame_even.get_msg_type() >= 5 && frame_even.get_msg_type() <= 8);
    const bool odd_surface = (frame_odd.get_msg_type() >= 5 && frame_odd.get_msg_type() <= 8);
    if (even_surface != odd_surface)
        return position;

    // Decode altitude from the most recent frame.
    position.altitude = decode_altitude_for_frame(newest, position.alt_valid);

    const uint8_t* frame_data_even = frame_even.get_raw_data();
    const uint8_t* frame_data_odd = frame_odd.get_raw_data();

    const uint32_t latcprE = ((static_cast<uint32_t>(frame_data_even[6]) & 3U) << 15) |
                             (static_cast<uint32_t>(frame_data_even[7]) << 7) |
                             (static_cast<uint32_t>(frame_data_even[8]) >> 1);
    const uint32_t loncprE = ((static_cast<uint32_t>(frame_data_even[8]) & 1U) << 16) |
                             (static_cast<uint32_t>(frame_data_even[9]) << 8) |
                             static_cast<uint32_t>(frame_data_even[10]);

    const uint32_t latcprO = ((static_cast<uint32_t>(frame_data_odd[6]) & 3U) << 15) |
                             (static_cast<uint32_t>(frame_data_odd[7]) << 7) |
                             (static_cast<uint32_t>(frame_data_odd[8]) >> 1);
    const uint32_t loncprO = ((static_cast<uint32_t>(frame_data_odd[8]) & 1U) << 16) |
                             (static_cast<uint32_t>(frame_data_odd[9]) << 8) |
                             static_cast<uint32_t>(frame_data_odd[10]);

    const float cpr_lon_even = static_cast<float>(loncprE) / CPR_MAX_VALUE;
    const float cpr_lon_odd = static_cast<float>(loncprO) / CPR_MAX_VALUE;
    const float cpr_lat_even = static_cast<float>(latcprE) / CPR_MAX_VALUE;
    const float cpr_lat_odd = static_cast<float>(latcprO) / CPR_MAX_VALUE;

    const float range = is_surface ? 90.0f : 360.0f;
    const float dlatE = range / 60.0f;
    const float dlatO = range / 59.0f;

    const float j = floorf(((59.0f * cpr_lat_even) - (60.0f * cpr_lat_odd)) + 0.5f);
    float latE = dlatE * (cpr_mod(j, 60.0f) + cpr_lat_even);
    float latO = dlatO * (cpr_mod(j, 59.0f) + cpr_lat_odd);

    if (!is_surface) {
        if (latE >= 270.0f) latE -= 360.0f;
        if (latO >= 270.0f) latO -= 360.0f;
    }

    // Both frames must lie in the same CPR latitude transition zone.
    if (cpr_NL(latE) != cpr_NL(latO))
        return position;

    if (use_even) {
        const int nl = cpr_NL(latE);
        const int ni = cpr_N(latE, 0);
        const float Dlon = range / static_cast<float>(ni);
        const float m = floorf((cpr_lon_even * static_cast<float>(nl - 1)) - (cpr_lon_odd * static_cast<float>(nl)) + 0.5f);
        position.longitude = Dlon * (cpr_mod(m, static_cast<float>(ni)) + cpr_lon_even);
        position.latitude = latE;
    } else {
        const int nl = cpr_NL(latO);
        const int ni = cpr_N(latO, 1);
        const float Dlon = range / static_cast<float>(ni);
        const float m = floorf((cpr_lon_even * static_cast<float>(nl - 1)) - (cpr_lon_odd * static_cast<float>(nl)) + 0.5f);
        position.longitude = Dlon * (cpr_mod(m, static_cast<float>(ni)) + cpr_lon_odd);
        position.latitude = latO;
    }

    if (!is_surface) {
        if (position.longitude >= 180.0f)
            position.longitude -= 360.0f;
    }

    position.pos_valid = true;
    return position;
}

// Single-frame local CPR decoding per DO-260B.
// Enforces <= 180 NM range check for airborne frames and <= 45 NM for surface frames.
adsb_pos decode_frame_pos_local(ADSBFrame& frame, float ref_lat, float ref_lon, bool surface) {
    adsb_pos position{false, false, 0.0f, 0.0f, 0};

    if (ref_lat < -90.0f || ref_lat > 90.0f || ref_lon < -180.0f || ref_lon > 180.0f)
        return position;

    position.altitude = decode_altitude_for_frame(frame, position.alt_valid);

    const uint8_t* raw_data = frame.get_raw_data();
    const int is_odd = (raw_data[6] & 0x04U) ? 1 : 0;

    const uint32_t latcpr = ((static_cast<uint32_t>(raw_data[6]) & 3U) << 15) |
                            (static_cast<uint32_t>(raw_data[7]) << 7) |
                            (static_cast<uint32_t>(raw_data[8]) >> 1);
    const uint32_t loncpr = ((static_cast<uint32_t>(raw_data[8]) & 1U) << 16) |
                            (static_cast<uint32_t>(raw_data[9]) << 8) |
                            static_cast<uint32_t>(raw_data[10]);

    const float cpr_lat = static_cast<float>(latcpr) / CPR_MAX_VALUE;
    const float cpr_lon = static_cast<float>(loncpr) / CPR_MAX_VALUE;
    const float range = surface ? 90.0f : 360.0f;

    const float dlat = range / static_cast<float>(60 - is_odd);
    const float j = floorf(ref_lat / dlat) + floorf(0.5f + (cpr_mod(ref_lat, dlat) / dlat) - cpr_lat);
    const float lat = dlat * (j + cpr_lat);

    if (lat < -90.0f || lat > 90.0f)
        return position;

    const int ni = cpr_N(lat, is_odd);
    const float dlon = range / static_cast<float>(ni);
    const float m = floorf(ref_lon / dlon) + floorf(0.5f + (cpr_mod(ref_lon, dlon) / dlon) - cpr_lon);
    float lon = dlon * (m + cpr_lon);

    while (lon >= 180.0f) lon -= 360.0f;
    while (lon < -180.0f) lon += 360.0f;

    // Equirectangular NM distance sanity check.
    const float dlat_deg = lat - ref_lat;
    float dlon_deg = lon - ref_lon;
    if (dlon_deg > 180.0f) dlon_deg -= 360.0f;
    if (dlon_deg < -180.0f) dlon_deg += 360.0f;

    const float cos_lat = sin_f32((static_cast<float>(PI) * 0.5f) - (ref_lat * (static_cast<float>(PI) / 180.0f)));
    const float dx_nm = dlon_deg * 60.0f * cos_lat;
    const float dy_nm = dlat_deg * 60.0f;
    const float max_nm = surface ? 45.0f : 180.0f;

    if ((dx_nm * dx_nm) + (dy_nm * dy_nm) > (max_nm * max_nm))
        return position;

    position.latitude = lat;
    position.longitude = lon;
    position.pos_valid = true;
    return position;
}

void encode_frame_velo(ADSBFrame& frame, const uint32_t ICAO_address, const uint32_t speed, const float angle, const int32_t v_rate) {
    const float rad = angle * (static_cast<float>(PI) / 180.0f);
    const int32_t velo_ew = static_cast<int32_t>(sin_f32(rad) * static_cast<float>(speed));
    const int32_t velo_ns = static_cast<int32_t>(sin_f32((static_cast<float>(PI) * 0.5f) - rad) * static_cast<float>(speed));

    const uint32_t v_rate_coded_abs = static_cast<uint32_t>(std::abs(v_rate) / 64) + 1U;
    const uint32_t velo_ew_abs = static_cast<uint32_t>(std::abs(velo_ew)) + 1U;
    const uint32_t velo_ns_abs = static_cast<uint32_t>(std::abs(velo_ns)) + 1U;

    make_frame_adsb(frame, ICAO_address);           // Header DF=17 (112 bits)
    frame.push_byte((TC_AIRBORNE_VELO << 3) | 1U);  // TC=19, ST=1 (ground speed subsonic)

    frame.push_byte(static_cast<uint8_t>(((velo_ew < 0 ? 1U : 0U) << 2) | ((velo_ew_abs >> 8) & 0x03U)));
    frame.push_byte(static_cast<uint8_t>(velo_ew_abs & 0xFFU));
    frame.push_byte(static_cast<uint8_t>(((velo_ns < 0 ? 1U : 0U) << 7) | ((velo_ns_abs >> 3) & 0x7FU)));
    frame.push_byte(static_cast<uint8_t>(((velo_ns_abs << 5) & 0xE0U) | ((v_rate < 0 ? 1U : 0U) << 3) | ((v_rate_coded_abs >> 6) & 0x07U)));
    frame.push_byte(static_cast<uint8_t>((v_rate_coded_abs << 2) & 0xFCU));
    frame.push_byte(0);

    frame.make_CRC();
}

adsb_vel decode_frame_velo(ADSBFrame& frame) {
    adsb_vel velo{false, SPD_GND, 0, 0, 0, false, false};

    const uint8_t* frame_data = frame.get_raw_data();
    const uint8_t velo_type = frame.get_msg_sub();

    if (velo_type >= 1 && velo_type <= 4) {
        const uint16_t raw_vr = static_cast<uint16_t>(((frame_data[8] & 0x07U) << 6) | (frame_data[9] >> 2));
        if (raw_vr != 0U) {
            velo.v_rate = (static_cast<int32_t>(raw_vr) - 1) * 64;
            if ((frame_data[8] & 0x08U) != 0U)
                velo.v_rate = -velo.v_rate;
            velo.v_rate_valid = true;
        }
    }

    if (velo_type == 1 || velo_type == 2) {  // Ground Speed
        const int32_t raw_ew = ((frame_data[5] & 0x03) << 8) | frame_data[6];
        const int32_t raw_ns = ((frame_data[7] & 0x7F) << 3) | (frame_data[8] >> 5);

        if (raw_ew && raw_ns) {
            int32_t velo_ew = raw_ew - 1;
            int32_t velo_ns = raw_ns - 1;

            if (velo_type == 2) {
                velo_ew <<= 2;
                velo_ns <<= 2;
            }

            if ((frame_data[5] & 0x04U) != 0U) velo_ew = -velo_ew;
            if ((frame_data[7] & 0x80U) != 0U) velo_ns = -velo_ns;

            velo.speed = fast_int_magnitude(velo_ns, velo_ew);
            velo.type = SPD_GND;
            velo.valid = true;

            if (velo.speed > 0) {
                int16_t heading_temp = static_cast<int16_t>(int_atan2(velo_ew, velo_ns));
                if (heading_temp < 0)
                    heading_temp = static_cast<int16_t>(heading_temp + 360);
                velo.heading = static_cast<uint16_t>(heading_temp % 360);
                velo.hdg_valid = true;
            }
        }
    } else if (velo_type == 3 || velo_type == 4) {  // Airspeed
        const bool sh = (frame_data[5] & 0x04U) != 0U;
        if (sh) {
            velo.heading = static_cast<uint16_t>(((((frame_data[5] & 0x03U) << 8) | frame_data[6]) * 45U) >> 7);
            velo.hdg_valid = true;
        }

        const int32_t raw = ((frame_data[7] & 0x7F) << 3) | (frame_data[8] >> 5);
        if (raw != 0) {
            velo.speed = raw - 1;
            velo.type = (frame_data[7] & 0x80U) ? SPD_TAS : SPD_IAS;
            if (velo_type == 4)
                velo.speed *= 4;
            velo.valid = true;
        }
    }

    return velo;
}

adsb_surface_vel decode_surface_vel(ADSBFrame& frame) {
    adsb_surface_vel sv{};
    const uint8_t* raw_data = frame.get_raw_data();

    const uint8_t mov = static_cast<uint8_t>(((raw_data[4] & 0x07U) << 4) | (raw_data[5] >> 4));
    if (mov == 1U) {
        sv.speed_kt = 0;
        sv.spd_valid = true;
    } else if (mov >= 2U && mov <= 8U) {
        sv.speed_kt = 1;  // 0.125 .. 0.875 kt rounded up for integer display
        sv.spd_valid = true;
    } else if (mov >= 9U && mov <= 12U) {
        sv.speed_kt = static_cast<uint8_t>(1U + ((mov - 9U + 2U) >> 2));
        sv.spd_valid = true;
    } else if (mov >= 13U && mov <= 38U) {
        sv.speed_kt = static_cast<uint8_t>(2U + ((mov - 13U + 1U) >> 1));
        sv.spd_valid = true;
    } else if (mov >= 39U && mov <= 93U) {
        sv.speed_kt = static_cast<uint8_t>(15U + (mov - 39U));
        sv.spd_valid = true;
    } else if (mov >= 94U && mov <= 108U) {
        sv.speed_kt = static_cast<uint8_t>(70U + ((mov - 94U) * 2U));
        sv.spd_valid = true;
    } else if (mov >= 109U && mov <= 123U) {
        sv.speed_kt = static_cast<uint8_t>(100U + ((mov - 109U) * 5U));
        sv.spd_valid = true;
    } else if (mov == 124U) {
        sv.speed_kt = 175U;
        sv.spd_valid = true;
    }

    if ((raw_data[5] & 0x08U) != 0U) {
        const uint8_t trk_raw = static_cast<uint8_t>(((raw_data[5] & 0x07U) << 4) | (raw_data[6] >> 4));
        sv.track = static_cast<uint16_t>((static_cast<uint16_t>(trk_raw) * 360U) >> 7);
        sv.trk_valid = true;
    }

    return sv;
}

adsb_emergency decode_frame_emergency(ADSBFrame& frame) {
    adsb_emergency em{};
    if (frame.get_msg_sub() != 1U)
        return em;

    const uint8_t* raw_data = frame.get_raw_data();
    em.status = static_cast<uint8_t>((raw_data[5] >> 5) & 0x07U);
    em.squawk = decode_squawk_code(raw_data + 5);
    em.valid = true;
    return em;
}

const char* emergency_status_str(uint8_t status) {
    switch (status) {
        case 1:
            return "EMERG";
        case 2:
            return "MED";
        case 3:
            return "MINFUEL";
        case 4:
            return "NORDO";
        case 5:
            return "UNLAWFUL";
        case 6:
            return "DOWNED";
        default:
            return "";
    }
}

adsb_target_state decode_frame_target_state(ADSBFrame& frame) {
    adsb_target_state ts{};
    const uint8_t* raw_data = frame.get_raw_data();
    const uint8_t subtype = static_cast<uint8_t>((raw_data[4] >> 1) & 0x03U);
    if (subtype != 1U)
        return ts;

    ts.alt_is_fms = (raw_data[5] & 0x80U) != 0U;
    const uint16_t raw_alt = static_cast<uint16_t>(((raw_data[5] & 0x7FU) << 4) | (raw_data[6] >> 4));
    if (raw_alt != 0U) {
        ts.selected_alt = static_cast<int32_t>(raw_alt - 1U) * 32;
        ts.alt_valid = true;
    }

    const uint16_t raw_baro = static_cast<uint16_t>(((raw_data[6] & 0x0FU) << 5) | (raw_data[7] >> 3));
    if (raw_baro != 0U) {
        ts.qnh_dhpa = static_cast<uint16_t>(8000U + ((raw_baro - 1U) * 8U));
        ts.qnh_valid = true;
    }

    return ts;
}

adsb_op_status decode_frame_op_status(ADSBFrame& frame) {
    adsb_op_status op{};
    op.version = frame.get_op_version();
    op.nacp = frame.get_nacp_value();
    op.sil = frame.get_sil_value();
    op.gva = frame.get_gva_value();
    op.sil_supp = frame.get_sil_supp() != 0U;
    return op;
}

} /* namespace adsb */
