/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2023 Bernd Herzog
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

#include "baseband_api.hpp"
#include "core_control.hpp"
#include "hal.h"
#include "lpc43xx_cpp.hpp"
#include "lz4.h"
#include "message.hpp"
#ifdef H4_SD_RX
#include "crc.hpp"
#include "file.hpp"
#include "image_read.hpp"
#include "sd_rx_images.hpp"
#endif

#include <cstring>

using namespace lpc43xx;
using namespace portapack;

static bool (*bundled_reloader)() = nullptr;
static bool bundled_intact = false;
static spi_flash::image_tag_t bundled_tag = spi_flash::image_tag_none;
#ifdef H4_SD_RX
static size_t bundled_limit = 0;
#endif
static spi_flash::image_tag_t loaded_m4_tag = spi_flash::image_tag_none;

void m4_invalidate_code_cache() {
    loaded_m4_tag = spi_flash::image_tag_none;
    bundled_intact = false;
}

void m4_set_bundled_reloader(bool (*reload)(), spi_flash::image_tag_t tag, size_t max_m4_size) {
    const bool had_bundled = bundled_reloader != nullptr;
    bundled_reloader = reload;
    bundled_intact = reload != nullptr;
    bundled_tag = reload ? tag : spi_flash::image_tag_none;
#ifdef H4_SD_RX
    bundled_limit = reload ? max_m4_size : 0;
#else
    (void)max_m4_size;
#endif
    if (reload) {
        loaded_m4_tag = tag;
    } else if (had_bundled) {
        loaded_m4_tag = spi_flash::image_tag_none;
    }
}

bool m4_has_bundled() {
    return bundled_reloader != nullptr;
}

void m4_restore_bundled() {
    if (bundled_reloader && !bundled_intact) {
        loaded_m4_tag = spi_flash::image_tag_none;
        bundled_intact = bundled_reloader();
        // Never reset the M4 into a stale or partially read executable.
        if (!bundled_intact)
            chDbgPanic("M4 reload failed");
        loaded_m4_tag = bundled_tag;
    }
}

#ifdef H4_SD_RX
static const SDBasebandEntry* find_sd_baseband(const spi_flash::image_tag_t image_tag) {
    for (size_t i = 0; i < sd_baseband_manifest_count; ++i) {
        const auto& entry = sd_baseband_manifest[i];
        if (image_tag == spi_flash::image_tag_t{entry.tag[0], entry.tag[1], entry.tag[2], entry.tag[3]})
            return &entry;
    }
    return nullptr;
}

static void format_sd_baseband_path(const char (&tag)[4], char16_t (&path)[18]) {
    path[0] = u'B';
    path[1] = u'A';
    path[2] = u'S';
    path[3] = u'E';
    path[4] = u'B';
    path[5] = u'A';
    path[6] = u'N';
    path[7] = u'D';
    path[8] = u'/';
    path[9] = static_cast<char16_t>(static_cast<uint8_t>(tag[0]));
    path[10] = static_cast<char16_t>(static_cast<uint8_t>(tag[1]));
    path[11] = static_cast<char16_t>(static_cast<uint8_t>(tag[2]));
    path[12] = static_cast<char16_t>(static_cast<uint8_t>(tag[3]));
    path[13] = u'.';
    path[14] = u'b';
    path[15] = u'i';
    path[16] = u'n';
    path[17] = u'\0';
}

static bool load_sd_baseband(const SDBasebandEntry& entry, const memory::region_t to, const size_t max_size) {
    if (!entry.size || entry.size > max_size || entry.size > to.size())
        return false;

    char16_t path[18];
    format_sd_baseband_path(entry.tag, path);

    File file;
    if (file.open(path) || file.size() != entry.size)
        return false;

    loaded_m4_tag = spi_flash::image_tag_none;
    bundled_intact = false;

    auto* dst = reinterpret_cast<uint8_t*>(to.base());
    if (!ui::read_image_exact(file, dst, entry.size))
        return false;

    if (crc32_ieee(dst, entry.size) != entry.crc32)
        return false;

    loaded_m4_tag = spi_flash::image_tag_t{entry.tag[0], entry.tag[1], entry.tag[2], entry.tag[3]};
    return true;
}

bool m4_sd_image_present(const spi_flash::image_tag_t image_tag) {
    if (image_tag && loaded_m4_tag == image_tag)
        return true;
    const auto* entry = find_sd_baseband(image_tag);
    if (!entry)
        return true;
    char16_t path[18];
    format_sd_baseband_path(entry->tag, path);
    File file;
    return !file.open(path) && file.size() == entry->size;
}

bool m4_prepare_sd_image(const spi_flash::image_tag_t image_tag) {
    if (baseband::is_image_running())
        return false;
    m4_set_bundled_reloader(nullptr);
    if (image_tag && loaded_m4_tag == image_tag)
        return true;
    const auto* entry = find_sd_baseband(image_tag);
    if (!entry)
        return true;
    return load_sd_baseband(*entry, memory::map::m4_code, memory::map::m4_code.size());
}
#endif

bool m4_init(const spi_flash::image_tag_t image_tag, const memory::region_t to, const bool full_reset) {
    const bool target_is_m4_code = !full_reset && to.base() == memory::map::m4_code.base();

    // M4 code RAM (0x10080000) holds only read-only .text/.rodata/.data LMA;
    // runtime .data/.bss live in Bank 1 (0x10000000). Re-booting the same tag
    // skips LZ4 decompression and SD I/O completely.
    if (target_is_m4_code && image_tag && loaded_m4_tag == image_tag) {
        m4_init_prepared(to.base(), false);
        return true;
    }

    // Prefer the running external app's bundled baseband when tags match.
    if (target_is_m4_code && bundled_reloader && image_tag && image_tag == bundled_tag) {
        m4_restore_bundled();
        m4_init_prepared(to.base(), false);
        return true;
    }

    const spi_flash::chunk_t* chunk = reinterpret_cast<const spi_flash::chunk_t*>(spi_flash::images.base());
    while (chunk->tag) {
        if (chunk->tag == image_tag) {
            const void* src = &chunk->data[0];
            void* dst = reinterpret_cast<void*>(to.base());

            if (target_is_m4_code) {
                loaded_m4_tag = spi_flash::image_tag_none;
                bundled_intact = false;
            }

            /* extract and initialize M4 code RAM */
            unlz4_len(src, dst, chunk->compressed_data_size);
            if (target_is_m4_code) {
                loaded_m4_tag = image_tag;
            }

            m4_init_prepared(to.base(), full_reset);
            return true;
        }
        chunk = chunk->next();
    }

#ifdef H4_SD_RX
    if (target_is_m4_code) {
        if (const auto* entry = find_sd_baseband(image_tag)) {
            const size_t max_size = bundled_reloader ? bundled_limit : to.size();
            if (!load_sd_baseband(*entry, to, max_size)) {
                return false;
            }
            m4_init_prepared(to.base(), false);
            return true;
        }
    }
#endif

    return false;
}

void m4_init_prepared(const uint32_t m4_code, const bool full_reset) {
    /* M4 core is assumed to be sleeping with interrupts off, so we can mess
     * with its address space and RAM without concern.
     */
    LPC_CREG->M4MEMMAP = m4_code;

    /* Reset M4 core and optionally all peripherals */
    LPC_RGU->RESET_CTRL[0] = (full_reset) ? (1 << 1)    // PERIPH_RST
                                          : (1 << 13);  // M4_RST

    return;
}

void m4_request_shutdown() {
    baseband::shutdown();
}

void m0_halt() {
    rgu::reset(rgu::Reset::M0APP);
    while (true) {
        port_wait_for_interrupt();
    }
}
