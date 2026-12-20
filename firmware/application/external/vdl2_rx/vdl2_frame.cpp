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

#include "vdl2_frame.hpp"

namespace ui::external_app::vdl2_rx {

namespace {

constexpr uint8_t STX = 0x02;
constexpr uint8_t ETX = 0x03;
constexpr uint8_t ETB = 0x17;
constexpr uint8_t DEL = 0x7F;

// 4 octets, 7 bits each (the lowest is the address extension bit), sent reversed:
// 24 bits of address, 3 of type, 1 of command / response (bit 27).
void parse_address(const uint8_t* p, uint32_t& address, uint8_t& type, bool& cr) {
    uint32_t raw = 0;
    for (size_t i = 0; i < 4; i++)
        raw |= static_cast<uint32_t>(p[i] >> 1) << (7 * i);
    uint32_t v = 0;
    for (size_t i = 0; i < 28; i++)
        v |= ((raw >> i) & 1u) << (27 - i);
    address = v & 0xFFFFFFu;
    type = static_cast<uint8_t>((v >> 24) & 7u);
    cr = ((v >> 27) & 1u) != 0;
}

std::string text_of(const uint8_t* p, const size_t n) {
    std::string s{};
    s.reserve(n);
    for (size_t i = 0; i < n; i++) {
        const char c = static_cast<char>(p[i] & 0x7F);
        s += (c >= 32 && c < 127) ? c : ' ';
    }
    return s;
}

// Trim leading/trailing spaces only (preserves leading '.' in ACARS free text).
std::string trim_spaces(std::string s) {
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && s[start] == ' ')
        start++;
    return s.substr(start);
}

// Trim leading '.' / spaces and trailing spaces (for fixed-width reg and flight fields).
std::string trim_pad(std::string s) {
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '.'))
        start++;
    return s.substr(start);
}

bool is_icao_alpha(const uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

std::string parse_airport_code(const uint8_t* p, const size_t len) {
    if (len < 4)
        return {};
    std::string s{};
    s.reserve(4);
    for (size_t i = 0; i < 4; i++) {
        const uint8_t c = p[i];
        if (!is_icao_alpha(c))
            return {};
        s += static_cast<char>(c);
    }
    return s;
}

void append_uint(std::string& out, uint32_t v) {
    char buf[10];
    size_t i = 0;
    if (v == 0) {
        out += '0';
        return;
    }
    while (v > 0 && i < sizeof(buf)) {
        buf[i++] = static_cast<char>('0' + (v % 10));
        v /= 10;
    }
    while (i > 0)
        out += buf[--i];
}

void append_deg10(std::string& out, const int32_t val10, const char pos, const char neg) {
    const bool is_neg = val10 < 0;
    const uint32_t mag = static_cast<uint32_t>(is_neg ? -val10 : val10);
    append_uint(out, mag / 10);
    out += '.';
    out += static_cast<char>('0' + (mag % 10));
    out += is_neg ? neg : pos;
}

std::string format_khz(const uint32_t khz) {
    std::string out{};
    append_uint(out, khz / 1000);
    out += '.';
    const uint32_t frac = khz % 1000;
    out += static_cast<char>('0' + (frac / 100));
    out += static_cast<char>('0' + ((frac / 10) % 10));
    out += static_cast<char>('0' + (frac % 10));
    return out;
}

// Parse XID / GSIF TLV groups (0x80 public, 0xF0 VDL2 private parameters).
void parse_xid(const uint8_t* p, const size_t n, Frame& f) {
    if (n < 4 || p[0] != 0x82)  // General Purpose XID format identifier
        return;
    std::string nearest{};
    size_t off = 1;
    while (off + 3 <= n) {
        const uint8_t gid = p[off];
        const size_t glen = (static_cast<size_t>(p[off + 1]) << 8) | p[off + 2];
        off += 3;
        if (off + glen > n)
            break;
        if (gid == 0xF0) {
            size_t t = off;
            const size_t end = off + glen;
            while (t + 2 <= end) {
                const uint8_t pid = p[t];
                const size_t plen = p[t + 1];
                t += 2;
                if (t + plen > end)
                    break;
                const uint8_t* val = p + t;
                switch (pid) {
                    case 0x82:  // Ground station airport coverage (4-char ICAO)
                    case 0x42:  // Air-initiated destination airport (4-char ICAO)
                        if (f.gs_airport.empty())
                            f.gs_airport = parse_airport_code(val, plen);
                        break;
                    case 0x83:  // Nearest airport ID (4-char ICAO)
                        if (nearest.empty())
                            nearest = parse_airport_code(val, plen);
                        break;
                    case 0x86:  // Ground station location (12-bit signed lat/lon in 0.1 deg)
                    case 0x43:  // Aircraft location (same 3-byte packing, optional alt byte)
                        if (plen >= 3 && f.gs_position.empty()) {
                            auto s12 = [](int32_t v) -> int32_t {
                                return (v & 0x800) ? (v - 0x1000) : v;
                            };
                            const int32_t lat10 = s12((static_cast<int32_t>(val[0]) << 4) | (val[1] >> 4));
                            const int32_t lon10 = s12((static_cast<int32_t>(val[1] & 0x0F) << 8) | val[2]);
                            if (lat10 >= -900 && lat10 <= 900 && lon10 >= -1800 && lon10 <= 1800) {
                                append_deg10(f.gs_position, lat10, 'N', 'S');
                                f.gs_position += ' ';
                                append_deg10(f.gs_position, lon10, 'E', 'W');
                            }
                        }
                        break;
                    case 0x81:  // Frequency support list (6 bytes/entry: mod/freq[2] + addr[4])
                        for (size_t e = 0; e + 6 <= plen && f.gs_alt_freq.empty(); e += 6) {
                            const uint32_t code = (static_cast<uint32_t>(val[e] & 0x0F) << 8) | val[e + 1];
                            const uint32_t khz = 118000u + code * 25u;
                            if (khz >= 136000u && khz <= 137000u)
                                f.gs_alt_freq = format_khz(khz);
                        }
                        break;
                    default:
                        break;
                }
                t += plen;
            }
        }
        off += glen;
    }
    if (f.gs_airport.empty() && !nearest.empty())
        f.gs_airport = nearest;
}

Frame::SubType classify_u_frame(const uint8_t control) {
    switch (control & 0xEFu) {  // mask P/F bit
        case 0xAF:
            return Frame::SubType::XID;
        case 0x03:
            return Frame::SubType::UI;
        case 0x2F:
            return Frame::SubType::SABM;
        case 0x43:
            return Frame::SubType::DISC;
        case 0x0F:
            return Frame::SubType::DM;
        case 0x63:
            return Frame::SubType::UA;
        case 0x87:
            return Frame::SubType::FRMR;
        case 0xE3:
            return Frame::SubType::TEST;
        default:
            return Frame::SubType::U;
    }
}

Frame::SubType classify_data_payload(const uint8_t* info, const size_t len) {
    if (len == 0)
        return Frame::SubType::I;
    if (info[0] == 0x81)
        return Frame::SubType::CLNP;
    if (info[0] == 0x82)
        return Frame::SubType::ESIS;
    const uint8_t gfi = info[0] & 0x30u;
    if (len >= 3 && (gfi == 0x10u || gfi == 0x20u)) {
        // ISO 8208 / X.25 packet: check embedded CLNP (ATN / CPDLC / CM / ADS-C).
        const bool is_data = ((info[2] & 0x01u) == 0);
        const size_t hdr_len = (gfi == 0x20u) ? 4 : 3;
        if (is_data && len > hdr_len && info[hdr_len] == 0x81)
            return Frame::SubType::ATN;
        if (info[2] == 0x0B && len > 5) {
            for (size_t i = 3; i < len && i < 16; i++) {
                if (info[i] == 0x81)
                    return Frame::SubType::ATN;
            }
        }
        return Frame::SubType::X25;
    }
    return Frame::SubType::X25;
}

// ACARS block: mode, registration (7), technical ack, label (2), block id, [STX text], ETX or
// ETB, CRC (2), DEL. Characters carry an odd parity bit. Downlinks start their text with the
// message number (4) and the flight (6).
bool parse_acars(const uint8_t* p, size_t n, Frame& f, const bool truncated) {
    if (!truncated) {
        if (n >= 1 && (p[n - 1] & 0x7F) == DEL)
            n--;
        if (n < 15)
            return false;
        n -= 2;  // CRC
        if ((p[n - 1] & 0x7F) == ETX || (p[n - 1] & 0x7F) == ETB)
            n--;
    } else if (n < 13) {
        return false;
    }

    f.kind = Frame::Kind::ACARS;
    f.subtype = Frame::SubType::ACARS;
    f.mode = static_cast<char>(p[0] & 0x7F);
    f.reg = trim_pad(text_of(p + 1, 7));
    f.label = text_of(p + 9, 2);
    if ((p[10] & 0x7F) == DEL)
        f.label[1] = 'd';  // "_" + DEL: a general response
    f.block_id = static_cast<char>(p[11] & 0x7F);
    if (n <= 12 || (p[12] & 0x7F) != STX)
        return true;

    const uint8_t* t = p + 13;
    size_t len = n - 13;
    if (f.block_id >= '0' && f.block_id <= '9' && len >= 10) {
        f.msg_num = text_of(t, 4);
        f.flight = trim_pad(text_of(t + 4, 6));
        t += 10;
        len -= 10;
    }
    f.text = trim_spaces(text_of(t, len));
    return true;
}

}  // namespace

const char* subtype_name(Frame::SubType st) {
    switch (st) {
        case Frame::SubType::I:
            return "I";
        case Frame::SubType::RR:
            return "RR";
        case Frame::SubType::RNR:
            return "RNR";
        case Frame::SubType::REJ:
            return "REJ";
        case Frame::SubType::SREJ:
            return "SREJ";
        case Frame::SubType::XID:
            return "XID";
        case Frame::SubType::UI:
            return "UI";
        case Frame::SubType::SABM:
            return "SABM";
        case Frame::SubType::DISC:
            return "DISC";
        case Frame::SubType::DM:
            return "DM";
        case Frame::SubType::UA:
            return "UA";
        case Frame::SubType::FRMR:
            return "FRMR";
        case Frame::SubType::TEST:
            return "TEST";
        case Frame::SubType::U:
            return "U";
        case Frame::SubType::ACARS:
            return "ACARS";
        case Frame::SubType::X25:
            return "X25";
        case Frame::SubType::CLNP:
            return "CLNP";
        case Frame::SubType::ESIS:
            return "ES-IS";
        case Frame::SubType::ATN:
            return "ATN";
        default:
            return "LINK";
    }
}

bool parse_frame(const uint8_t* d, const size_t n, Frame& f, const bool truncated) {
    if (n < 9)
        return false;
    bool src_cr = false;
    parse_address(d, f.dst, f.dst_type, f.cr);
    parse_address(d + 4, f.src, f.src_type, src_cr);
    const uint8_t control = d[8];
    const uint8_t* info = d + 9;
    const size_t len = n - 9;

    if ((control & 3u) == 1u) {
        f.kind = Frame::Kind::Link;
        static constexpr Frame::SubType s_types[4] = {
            Frame::SubType::RR,
            Frame::SubType::RNR,
            Frame::SubType::REJ,
            Frame::SubType::SREJ,
        };
        f.subtype = s_types[(control >> 2) & 3u];
        return true;
    }
    if ((control & 3u) == 3u) {
        f.kind = Frame::Kind::Link;
        f.subtype = classify_u_frame(control);
        if (f.subtype == Frame::SubType::XID)
            parse_xid(info, len, f);
        return true;
    }

    // I-frame (bit 0 == 0)
    if (len > 3 && info[0] == 0xFF && info[1] == 0xFF && info[2] == 0x01)
        return parse_acars(info + 3, len - 3, f, truncated);
    f.kind = Frame::Kind::Data;
    f.subtype = classify_data_payload(info, len);
    return true;
}

}  // namespace ui::external_app::vdl2_rx
