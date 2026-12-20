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

#ifndef __ADSB_H__
#define __ADSB_H__

#include "adsb_frame.hpp"
#include "ui.hpp"

#include <cstring>
#include <string>

namespace adsb {

enum downlink_format {
    DF_ADSB = 17,
    DF_TISB = 18,
    DF_EHS_SQUAWK = 21,  // DF 21: Comm-B with identity reply.
};

enum type_code {
    TC_IDENT = 4,
    TC_AIRBORNE_POS = 11,
    TC_AIRBORNE_VELO = 19,
    TC_EMERGENCY = 28,
    TC_TARGET_STATE = 29,
    TC_OP_STATUS = 31
};

enum data_selector {
    BDS_ID = 0x20,
    BDS_ID_MARKS = 0x21,
    BDS_INTENT = 0x40,
    BDS_HEADING = 0x60
};

enum speed_type {
    SPD_GND = 0,  // Ground Speed
    SPD_IAS = 1,  // Indicated AirSpeed
    SPD_TAS = 2   // True AirSpeed
};

struct adsb_pos {
    bool pos_valid;
    bool alt_valid;
    float latitude;
    float longitude;
    int32_t altitude;
};

struct adsb_vel {
    bool valid;
    speed_type type;   // ground speed, IAS or TAS
    int32_t speed;     // knot
    uint16_t heading;  // degree
    int32_t v_rate;    // ft/min
    bool v_rate_valid{false};
    bool hdg_valid{false};
};

struct adsb_surface_vel {
    bool spd_valid{false};
    bool trk_valid{false};
    uint8_t speed_kt{0};
    uint16_t track{0};
};

struct adsb_emergency {
    bool valid{false};
    uint8_t status{0};
    uint16_t squawk{0};
};

struct adsb_target_state {
    bool alt_valid{false};
    bool qnh_valid{false};
    bool alt_is_fms{false};
    int32_t selected_alt{0};
    uint16_t qnh_dhpa{0};  // Pressure in 0.1 hPa (e.g. 10132 = 1013.2 hPa)
};

struct adsb_op_status {
    uint8_t version{0};
    uint8_t nacp{0};
    uint8_t sil{0};
    uint8_t gva{0};
    bool sil_supp{false};
};

inline constexpr float CPR_MAX_VALUE = 131072.0f;

inline constexpr float adsb_lat_lut[58] = {
    10.47047130f, 14.82817437f, 18.18626357f, 21.02939493f,
    23.54504487f, 25.82924707f, 27.93898710f, 29.91135686f,
    31.77209708f, 33.53993436f, 35.22899598f, 36.85025108f,
    38.41241892f, 39.92256684f, 41.38651832f, 42.80914012f,
    44.19454951f, 45.54626723f, 46.86733252f, 48.16039128f,
    49.42776439f, 50.67150166f, 51.89342469f, 53.09516153f,
    54.27817472f, 55.44378444f, 56.59318756f, 57.72747354f,
    58.84763776f, 59.95459277f, 61.04917774f, 62.13216659f,
    63.20427479f, 64.26616523f, 65.31845310f, 66.36171008f,
    67.39646774f, 68.42322022f, 69.44242631f, 70.45451075f,
    71.45986473f, 72.45884545f, 73.45177442f, 74.43893416f,
    75.42056257f, 76.39684391f, 77.36789461f, 78.33374083f,
    79.29428225f, 80.24923213f, 81.19801349f, 82.13956981f,
    83.07199445f, 83.99173563f, 84.89166191f, 85.75541621f,
    86.53536998f, 87.00000000f};

#include "mathdef.hpp"

inline constexpr float NZ = 15.0f;

void make_frame_adsb(ADSBFrame& frame, const uint32_t ICAO_address);

int32_t decode_ac12_altitude(uint16_t raw12, bool& valid);
int32_t decode_ac13_altitude(uint16_t raw13, bool& valid);
int32_t decode_gnss_altitude(uint16_t raw12, bool& valid);
uint16_t decode_squawk_code(const uint8_t* s);

void encode_frame_id(ADSBFrame& frame, const uint32_t ICAO_address, const std::string& callsign);
std::string decode_frame_id(ADSBFrame& frame);

void encode_frame_pos(ADSBFrame& frame, const uint32_t ICAO_address, const int32_t altitude, const float latitude, const float longitude, const uint32_t time_parity);

adsb_pos decode_frame_pos(ADSBFrame& frame_even, ADSBFrame& frame_odd);
adsb_pos decode_frame_pos_local(ADSBFrame& frame, float ref_lat, float ref_lon, bool surface = false);

void encode_frame_velo(ADSBFrame& frame, const uint32_t ICAO_address, const uint32_t speed, const float angle, const int32_t v_rate);

adsb_vel decode_frame_velo(ADSBFrame& frame);
adsb_surface_vel decode_surface_vel(ADSBFrame& frame);
adsb_emergency decode_frame_emergency(ADSBFrame& frame);
const char* emergency_status_str(uint8_t status);
adsb_target_state decode_frame_target_state(ADSBFrame& frame);
adsb_op_status decode_frame_op_status(ADSBFrame& frame);

void encode_frame_squawk(ADSBFrame& frame, const uint32_t ICAO_address, const uint16_t squawk);

} /* namespace adsb */

#endif /*__ADSB_H__*/
