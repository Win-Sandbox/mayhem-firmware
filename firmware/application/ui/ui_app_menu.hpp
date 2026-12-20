// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>

namespace ui::app_menu {

// Balance list pages while keeping a fixed capacity for all page offsets.
constexpr int rows_per_page(int count, int limit) {
    if (count <= 0 || limit <= 0) return 0;
    const int pages = 1 + (count - 1) / limit;
    return 1 + (count - 1) / pages;
}

// Touch End may carry a stale coordinate. Only confirmed Move samples
// can change pages. Reject short drags and predominantly vertical gestures.
constexpr int swipe_page(int dx, int dy, int width) {
    const int travel = dx < 0 ? -dx : dx;
    const int drift = dy < 0 ? -dy : dy;
    if (travel < std::max(40, width / 5) || travel < 3 * drift) return 0;
    return dx < 0 ? 1 : -1;
}

inline char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// The same protocol may appear as ADS-B, ADSB-TX or adsbrx on disk.
// Ignore separators in both names and queries without allocating per file.
inline bool name_separator(char c) {
    return c == '-' || c == '_' || c == ' ';
}

inline void normalize(std::string& query) {
    query.erase(std::remove_if(query.begin(), query.end(), name_separator), query.end());
    for (auto& c : query) c = ascii_lower(c);
}

inline bool name_contains(const char* name, const std::string& query) {
    if (!name || query.empty()) return false;
    for (; *name; ++name) {
        size_t matched = 0;
        for (auto p = name; *p; ++p) {
            if (name_separator(*p)) continue;
            if (ascii_lower(*p) != query[matched]) break;
            if (++matched == query.size()) return true;
        }
    }
    return false;
}

// The UI thread publishes only completed menu transitions to the USB shell.
// Timing starts at population, so it excludes USB latency and input polling.
inline uint32_t menu_start{};
inline bool awaiting_paint{};
// Only the initial splash and home screen can prefetch SD menu metadata.
inline bool can_prefetch{};
inline std::atomic<uint32_t> last_menu_ms{0};

// Ease out over nine LCD syncs with integer arithmetic.
constexpr int sweep_frames = 9;
constexpr int sweep_offset(int travel, int frame) {
    const int remaining = sweep_frames - 1 - frame;
    return travel - (travel * remaining * remaining + 32) / 64;
}

// Indexed by directory order. A full cache, card change or reordered entry is
// a miss, never a reason to hide an app. The index is only a menu hint. No
// application can be launched from cached metadata.
class CategoryIndex {
   public:
    static constexpr size_t capacity = 128;
    static constexpr uint8_t unknown = 0xff;
    struct Key {
        uint32_t name_size;
        uint32_t modified;
    };

    template <typename Char>
    static Key key(const Char* name, uint32_t size, uint16_t date, uint16_t time) {
        uint32_t hash = 2166136261u;
        for (; *name; ++name)
            hash = (hash ^ static_cast<uint32_t>(*name)) * 16777619u;
        return {hash ^ size, (static_cast<uint32_t>(date) << 16) | time};
    }

    uint8_t lookup(size_t slot, Key key) const {
        if (slot >= capacity || keys_[slot].name_size != key.name_size ||
            keys_[slot].modified != key.modified || !categories_[slot])
            return unknown;
        return categories_[slot] - 1;
    }

    void put(size_t slot, Key key, uint8_t category) {
        if (slot >= capacity) return;
        keys_[slot] = key;
        categories_[slot] = category + 1;
    }

    void clear() {
        std::fill_n(categories_, capacity, 0);
    }

   private:
    Key keys_[capacity]{};
    uint8_t categories_[capacity]{};
};

}  // namespace ui::app_menu
