/*
 * Copyright (C) 2026 Frederic BORRY - ADRASEC 31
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

#include "beacon.hpp"
#include <cstdio>
#include "string_format.hpp"

// Some but not all methods of beacon class have been externalized in .cpp file
// This has been done to try and optimize application size by preventing the compiler to inline methods
namespace ui::external_app::epirb_rx {

void Beacon::simpleCorrection(bool isBCH1) {
    const int endBit = isBCH1 ? 106 : 144;
    const int n = isBCH1 ? 82 : 38;
    const int deg = isBCH1 ? (BCH_21_POLY_LENGTH - 1) : (BCH_12_POLY_LENGTH - 1);
    const uint32_t poly = static_cast<uint32_t>(isBCH1 ? BCH_21_POLYNOMIAL : BCH_12_POLYNOMIAL);
    const uint32_t target = isBCH1 ? (computedBch1 ^ bch1) : (computedBch2 ^ bch2);
    if (target == 0) {
        return;
    }

    // Single-bit syndromes s[k] = x^k mod poly (k = 0 is last parity bit endBit).
    uint32_t syn[82];
    uint32_t s = 1u;
    const uint32_t msb = 1u << deg;
    for (int k = 0; k < n; ++k) {
        syn[k] = s;
        s <<= 1;
        if (s & msb) {
            s ^= poly;
        }
    }

    auto accept = [&]() {
        if (isBCH1) {
            bch1 = static_cast<uint32_t>(getBits(86, 106));
            computedBch1 = static_cast<uint32_t>(computeBCH1());
            bch1Corrected = true;
        } else {
            bch2 = static_cast<uint32_t>(getBits(133, 144));
            computedBch2 = static_cast<uint32_t>(computeBCH2());
            bch2Corrected = true;
        }
    };

    // 1-bit errors across full codeword (data + parity).
    for (int i = 0; i < n; ++i) {
        if (syn[i] == target) {
            flipBit(endBit - i);
            accept();
            return;
        }
    }

    // 2-bit errors across full codeword (data + parity).
    for (int i = 0; i < n - 1; ++i) {
        const uint32_t si = target ^ syn[i];
        for (int j = i + 1; j < n; ++j) {
            if (syn[j] == si) {
                flipBit(endBit - i);
                flipBit(endBit - j);
                accept();
                return;
            }
        }
    }

    // 3-bit errors for BCH-1 (d = 7, t = 3).
    if (isBCH1) {
        for (int i = 0; i < n - 2; ++i) {
            const uint32_t si = target ^ syn[i];
            for (int j = i + 1; j < n - 1; ++j) {
                const uint32_t sij = si ^ syn[j];
                for (int k = j + 1; k < n; ++k) {
                    if (syn[k] == sij) {
                        flipBit(endBit - i);
                        flipBit(endBit - j);
                        flipBit(endBit - k);
                        accept();
                        return;
                    }
                }
            }
        }
    }
}

size_t Beacon::formatSummary(char* buffer, bool with_time) {
    size_t result = 0;
    if (with_time) {
        result += formatTime(buffer);
        buffer[result++] = '-';
    }
    result += sprintf((buffer + result), "%4s-%5s-", shortId().c_str(), getType());
    if (location.isUnknown()) {
        result += sprintf((buffer + result), "      ");
    } else {
        result += location.toString((buffer + result), Location::LocationFormat::MAIDENHEAD_LOCATOR);
    }
    result += sprintf((buffer + result), "[%s%s%s]", isFrameValid() ? (bch1Corrected || bch2Corrected) ? STR_COLOR_YELLOW : STR_COLOR_GREEN : STR_COLOR_RED, getSatus().c_str(), STR_COLOR_WHITE);
    return result;
}

bool Beacon::isFrameValid() {
    return isBch1Valid() && ((!hasBch2) || isBch2Valid()) && (!isEmpty);
}

std::string Beacon::shortId() {
    std::string result = std::string(hexId);
    return (result.size() >= 4) ? result.substr(0, 4) : result;
}

size_t Beacon::formatTime(char* buffer) {
    return sprintf(buffer, "%02d:%02d:%02d", date.hour(), date.minute(), date.second());
}

}  // namespace ui::external_app::epirb_rx
