// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>

namespace ui::nx_mark {

// Scan conversion of the two paths in https://www.nextorix.dev/assets/favicon.svg
// after its translate(6 0). Scanline spans are half-open. The two facing
// diagonals are x+y=514 and x+y=546, leaving 32 design units of clear space.
constexpr int width(int height) {
    return (582 * height + 273) / 546;
}

template <typename Emit>
constexpr void rasterize(int height, Emit emit) {
    const int unit = 2 * height;
    // Round an intersection to the nearest pixel boundary. Sampling at the
    // row center keeps the two 45-degree edges parallel at every size.
    const auto edge = [](int x) { return (x + 546) / 1092; };
    const int tip = edge(582 * unit);
    for (int row = 0; row < height; ++row) {
        const int y = (2 * row + 1) * 546;
        const int diagonal = edge(546 * unit - y);
        if (y < 508 * unit) {
            const int left = edge(6 * unit);
            int end = edge(y < 254 * unit ? 6 * unit + y : 514 * unit - y);
            // At title-bar scale the geometric gap is less than one pixel.
            if (end >= diagonal) end = diagonal - 1;
            if (end > left) emit(row, left, end);
        }
        if (y < unit) continue;
        if (y < 39 * unit) {
            emit(row, edge(444 * unit), tip);
        } else if (y < 76 * unit) {
            emit(row, diagonal, tip);
        } else {
            const int right = edge(y < 307 * unit ? 620 * unit - y : 6 * unit + y);
            if (right > diagonal) emit(row, diagonal, right);
            if (y < 139 * unit) emit(row, edge(544 * unit), tip);
        }
    }
}

}  // namespace ui::nx_mark
