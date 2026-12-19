#ifndef IMAGE_READ_HPP
#define IMAGE_READ_HPP

#include "file.hpp"
#include "hal.h"
#include <algorithm>

namespace ui {

// FatFs may request an entire FAT cluster from SDIO. Bound each read to
// the hardware DMA descriptor capacity even on cards with larger clusters.
inline bool read_image_exact(File& app, void* target, size_t size) {
    constexpr size_t max_read = LPC_SDC_SDIO_DESCRIPTOR_COUNT * LPC_SDC_SDIO_MAX_DESCRIPTOR_BYTES;
    auto* destination = static_cast<uint8_t*>(target);
    while (size) {
        const size_t count = std::min(size, max_read);
        const auto result = app.read(destination, count);
        if (!result || result.value() != count)
            return false;
        destination += count;
        size -= count;
    }
    return true;
}

}  // namespace ui

#endif
