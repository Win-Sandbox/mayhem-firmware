#include "ui_external_items_menu_loader.hpp"

#include "sd_card.hpp"
#include "ui_app_menu.hpp"

#include <atomic>
#include <memory>
#include "file_path.hpp"
#include "ui_standalone_view.hpp"

#include "i2cdevmanager.hpp"
#include "i2cdev_ppmod.hpp"
#include "core_control.hpp"
#include "image_read.hpp"

namespace ui {

namespace {
std::string bundled_app_name;
size_t bundled_offset = 0;
size_t bundled_size = 0;
uint32_t bundled_checksum = 0;

inline std::filesystem::path external_app_path(const std::string& app_name) {
    return apps_dir / std::filesystem::path{app_name + ".ppma"};
}

// Re-copies the bundled baseband after another image overwrote it in m4_code.
bool reload_bundled_baseband() {
    File app;
    if (app.open(external_app_path(bundled_app_name)))
        return false;
    if (app.size() != bundled_offset + bundled_size + sizeof(uint32_t))
        return false;
    if (!app.seek(bundled_offset))
        return false;

    const auto address = portapack::memory::map::m4_code.base();
    if (!read_image_exact(app, reinterpret_cast<void*>(address), bundled_size))
        return false;
    return simple_checksum(address, bundled_size) == bundled_checksum;
}

// Keep the bitmap and its backing pixels in one allocation. Each item's
// selection callback retains ownership for as long as the grid uses its icon.
struct MenuBitmap {
    uint8_t pixels[32];
    Bitmap bitmap{{16, 16}, pixels};

    explicit MenuBitmap(const uint8_t* data) {
        memcpy(pixels, data, sizeof(pixels));
    }
};

bool valid_menu_name(const uint8_t (&name)[16], app_location_t location) {
    return name[0] && memchr(name, 0, sizeof(name)) && location <= app_location_t::TRX;
}

bool valid_standalone_metadata(uint32_t version, const uint8_t (&name)[16], app_location_t location, uint64_t binary_size) {
    // Standalone linkers and the relocation window both use 64 KiB.
    const size_t header_size = version == 1
                                   ? offsetof(standalone_application_information_t, PaintViewMirror)
                                   : sizeof(standalone_application_information_t);
    return version > 0 && version <= CURRENT_STANDALONE_APPLICATION_API_VERSION &&
           valid_menu_name(name, location) &&
           binary_size >= header_size && binary_size <= 64 * 1024;
}

bool read_menu_header(File& app, application_information_t& info) {
    const auto file_size = app.size();
    if (file_size < sizeof(info) + sizeof(uint32_t) ||
        file_size > portapack::memory::map::m4_code.size() + sizeof(uint32_t) ||
        file_size % sizeof(uint32_t) != 0 ||
        !read_image_exact(app, &info, sizeof(info)) ||
        !valid_menu_name(info.app_name, info.menu_location))
        return false;

    if (info.header_version != CURRENT_HEADER_VERSION)
        return false;
    return true;
}

bool read_menu_header(File& app, standalone_application_information_t& info) {
    if (!read_image_exact(app, &info, offsetof(standalone_application_information_t, initialize)) ||
        !valid_standalone_metadata(info.header_version, info.app_name,
                                   info.menu_location, app.size()))
        return false;
    return true;
}

using app_menu::CategoryIndex;
using std::filesystem::directory_iterator;

CategoryIndex categories{};
std::atomic<bool> invalidate_pending{false};
std::atomic<bool> usb_open{false};
std::atomic<systime_t> usb_idle_since{0};
uint16_t mount_id{};
directory_iterator pending{};
std::unique_ptr<File> pending_reader;
size_t position{};
enum class ScanPhase { Idle, Apps, Standalone, Done };
ScanPhase phase{};

CategoryIndex::Key file_key(const std::filesystem::directory_entry& entry) {
    return CategoryIndex::key(entry.fname, entry.fsize, entry.fdate, entry.ftime);
}

void prepare_index() {
    if (mount_id == sd_card::fs.id && !invalidate_pending.load(std::memory_order_relaxed)) return;
    invalidate_pending.store(false, std::memory_order_relaxed);
    mount_id = sd_card::fs.id;
    categories.clear();
    pending = directory_iterator{};
    pending_reader.reset();
    position = 0;
    phase = ScanPhase::Idle;
}

void finish_scan() {
    pending = directory_iterator{};
    pending_reader.reset();
    phase = ScanPhase::Done;
}

// A File embeds a sector buffer. Reuse a single heap allocation for the
// entire pass, but release the FAT handle before returning to the event loop.
template <typename Info>
bool read_header_at(std::unique_ptr<File>& reader, const std::filesystem::path& path, Info& info) {
    if (!reader) reader = std::make_unique<File>();
    if (reader->open(path)) return false;
    const bool ok = read_menu_header(*reader, info);
    reader->close();
    return ok;
}

template <typename Info>
void cache_header(const std::filesystem::directory_entry& entry) {
    Info info{};
    if (!read_header_at(pending_reader, apps_dir / entry.path(), info)) return;
    const auto category = app_category(info.menu_location, reinterpret_cast<const char*>(info.app_name));
    categories.put(position, file_key(entry), static_cast<uint8_t>(category));
}

}  // namespace

void ExternalItemsMenuLoader::usb_file_activity(bool open, bool modified) {
    // USB and UI run on different threads. Only the UI may touch the cursor.
    if (!open) {
        if (modified) invalidate_pending.store(true, std::memory_order_relaxed);
        usb_idle_since.store(chTimeNow(), std::memory_order_relaxed);
    }
    usb_open.store(open, std::memory_order_release);
}

void ExternalItemsMenuLoader::warm_cache() {
    if (sd_card::status() != sd_card::Status::Mounted) return;
    // Batch uploads alternate between write and readback. Wait for the end
    // of a batch instead of restarting two directory scans on each close.
    if (usb_open.load(std::memory_order_acquire)) return;
    const auto idle_since = usb_idle_since.load(std::memory_order_relaxed);
    if (idle_since && chTimeNow() - idle_since < MS2ST(1200)) return;
    prepare_index();
    if (phase == ScanPhase::Done) return;
    if (phase == ScanPhase::Idle) {
        phase = ScanPhase::Apps;
        pending = directory_iterator{apps_dir, u"*.ppma"};
    }

    // At most two file headers per idle home frame. Yield after the first
    // slow read. Use the exact same filters and order as the foreground scan.
    const auto start = chTimeNow();
    for (int count = 0; count < 2; ++count) {
        if (usb_open.load(std::memory_order_acquire)) return;
        if (position >= CategoryIndex::capacity) return finish_scan();
        if (!(pending != directory_iterator{})) {
            if (phase == ScanPhase::Standalone) return finish_scan();
            phase = ScanPhase::Standalone;
            pending = directory_iterator{apps_dir, u"*.ppmp"};
            if (!(pending != directory_iterator{})) return finish_scan();
        }
        const auto& entry = *pending;
        if (std::filesystem::is_regular_file(entry.status())) {
            if (phase == ScanPhase::Standalone)
                cache_header<standalone_application_information_t>(entry);
            else
                cache_header<application_information_t>(entry);
            ++position;
        }
        ++pending;
        if (chTimeNow() - start >= MS2ST(2)) break;
    }
}

// iterates over all possible ext apps-s, and if it is runnable on the current system, it'll call the callback, and pass minimal info. used to print to console, and for autostart setting's app list. where the minimal info is enough
// please keep in sync with load_external_items
/* static */ void ExternalItemsMenuLoader::load_all_external_items_callback(std::function<void(AppInfoConsole&)> callback, bool module_included) {
    if (!callback) return;

    auto dev = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);

    if (dev && module_included) {
        auto device_info = dev->readDeviceInfo();

        if (device_info.has_value()) {
            for (uint32_t i = 0; i < device_info->application_count; i++) {
                auto appInfo = dev->getStandaloneAppInfo(i);
                if (appInfo.has_value() == false) {
                    continue;
                }

                if (!valid_standalone_metadata(appInfo->header_version, appInfo->app_name, appInfo->menu_location, appInfo->binary_size))
                    continue;

                AppInfoConsole appInfoConsole = {reinterpret_cast<char*>(&appInfo->app_name[0]), reinterpret_cast<char*>(&appInfo->app_name[0]), appInfo->menu_location};
                callback(appInfoConsole);
            }
        }
    }

    if (sd_card::status() != sd_card::Status::Mounted)
        return;

    std::unique_ptr<File> reader;
    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppma")) {
        if (!std::filesystem::is_regular_file(entry.status()))
            continue;
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        application_information_t application_information = {};
        if (!read_header_at(reader, filePath, application_information)) continue;

        bool versionMatches = VERSION_MD5 == application_information.app_version;

        if (versionMatches) {
            const auto appshortname = filename.stem().string();
            AppInfoConsole appInfoConsole = {appshortname.c_str(), reinterpret_cast<char*>(&application_information.app_name[0]), application_information.menu_location};
            callback(appInfoConsole);
        }
    }

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppmp")) {
        if (!std::filesystem::is_regular_file(entry.status()))
            continue;
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        standalone_application_information_t application_information = {};
        if (!read_header_at(reader, filePath, application_information)) continue;

        const auto appshortname = filename.stem().string();
        AppInfoConsole appInfoConsole = {appshortname.c_str(), reinterpret_cast<char*>(&application_information.app_name[0]), application_information.menu_location, true};
        callback(appInfoConsole);
    }
}

/* static */ std::vector<ExternalItemsMenuLoader::GridItemEx> ExternalItemsMenuLoader::load_external_items(AppCategory category, NavigationView& nav) {
    std::vector<GridItemEx> external_apps;

    auto dev = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);

    if (dev) {
        auto device_info = dev->readDeviceInfo();

        if (device_info.has_value()) {
            for (uint32_t i = 0; i < device_info->application_count; i++) {
                auto appInfo = dev->getStandaloneAppInfo(i);
                if (appInfo.has_value() == false) {
                    continue;
                }

                if (!valid_standalone_metadata(appInfo->header_version, appInfo->app_name, appInfo->menu_location, appInfo->binary_size))
                    continue;

                const auto* name = reinterpret_cast<const char*>(appInfo->app_name);
                if (app_category(appInfo->menu_location, name) != category)
                    continue;

                GridItemEx gridItem = {};
                gridItem.text = name;
                gridItem.detail = app_mode(appInfo->menu_location, name);

                gridItem.color = Color((uint16_t)appInfo->icon_color);

                auto icon = std::make_shared<MenuBitmap>(appInfo->bitmap_data);
                gridItem.bitmap = &icon->bitmap;

                gridItem.on_select = [&nav, icon, binary_size = appInfo->binary_size, i]() {
                    (void)icon;  // Own the icon until this menu item is destroyed.
                    auto dev2 = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);
                    if (dev2) {
                        dev2->lockDevice();
                        auto app_image = reinterpret_cast<uint8_t*>(portapack::memory::map::local_sram_0.base());
                        uint8_t errorcnt = 0;
                        for (size_t j = 0; j < binary_size; j += 128) {
                            errorcnt = 0;
                            do {
                                auto segment = dev2->downloadStandaloneApp(i, j);
                                if (segment.size() != 128) {
                                    errorcnt++;
                                    if (errorcnt > 5) {
                                        break;
                                    }
                                } else {
                                    std::copy_n(segment.begin(), std::min<size_t>(128, binary_size - j), app_image + j);
                                    break;
                                }
                            } while (1);  // when ok, break. when errorcnt > 5, break
                            if (errorcnt > 5) {
                                dev2->unlockDevice();
                                nav.display_modal("Error", "Unable to download app.");
                                return;
                            }
                        }

                        dev2->unlockDevice();
                        if (!run_module_app(nav, app_image, binary_size)) {
                            nav.display_modal("Error", "Unable to run downloaded app.");
                        }
                    } else
                        nav.display_modal("Error", "Unable to download app.");
                };

                gridItem.desired_position = -1;  // TODO: Where should we put the module's app icon? First? Last? Also configurable?

                external_apps.push_back(std::move(gridItem));
            }
        }
    }

    if (sd_card::status() != sd_card::Status::Mounted)
        return external_apps;

    prepare_index();
    // A foreground scan also finishes the background pass. Never keep an
    // open directory while the user is in another application.
    finish_scan();
    size_t next_slot = 0;
    std::unique_ptr<File> reader;

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppma")) {
        if (!std::filesystem::is_regular_file(entry.status()))
            continue;
        const auto slot = next_slot++;
        const auto key = file_key(entry);
        const auto cached = categories.lookup(slot, key);
        if (cached != CategoryIndex::unknown && cached != static_cast<uint8_t>(category)) continue;
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        application_information_t application_information = {};
        if (!read_header_at(reader, filePath, application_information)) continue;
        const auto* name = reinterpret_cast<const char*>(application_information.app_name);
        const auto actual = app_category(application_information.menu_location, name);
        categories.put(slot, key, static_cast<uint8_t>(actual));
        if (actual != category) continue;

        bool versionMatches = VERSION_MD5 == application_information.app_version;

        GridItemEx gridItem = {};
        gridItem.text = name;
        gridItem.detail = app_mode(application_information.menu_location, name);

        if (versionMatches) {
            gridItem.color = Color((uint16_t)application_information.icon_color);

            auto icon = std::make_shared<MenuBitmap>(application_information.bitmap_data);
            gridItem.bitmap = &icon->bitmap;

            gridItem.on_select = [&nav, icon, app_name = filename.stem().string()]() {
                (void)icon;  // Own the icon until this menu item is destroyed.
                if (!run_external_app(nav, app_name)) {
                    nav.display_modal("App unavailable", "Check the SD card.\nCopy the full APPS folder\nfrom this firmware build.");
                }
            };

            gridItem.desired_position = application_information.desired_menu_position;
        } else {
            gridItem.color = Theme::getInstance()->fg_light->foreground;

            gridItem.bitmap = &bitmap_sd_card_error;
            gridItem.detail = "VER";

            gridItem.on_select = [&nav]() {
                nav.display_modal("App version mismatch", "Replace APPS with the\nfolder from this firmware\nbuild, then reopen.");
            };

            gridItem.desired_position = application_information.desired_menu_position;
        }

        external_apps.push_back(std::move(gridItem));
    }

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppmp")) {
        if (!std::filesystem::is_regular_file(entry.status()))
            continue;
        const auto slot = next_slot++;
        const auto key = file_key(entry);
        const auto cached = categories.lookup(slot, key);
        if (cached != CategoryIndex::unknown && cached != static_cast<uint8_t>(category)) continue;
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        standalone_application_information_t application_information = {};
        if (!read_header_at(reader, filePath, application_information)) continue;
        const auto* name = reinterpret_cast<const char*>(application_information.app_name);
        const auto actual = app_category(application_information.menu_location, name);
        categories.put(slot, key, static_cast<uint8_t>(actual));
        if (actual != category) continue;

        GridItemEx gridItem = {};
        gridItem.text = name;
        gridItem.detail = app_mode(application_information.menu_location, name);

        gridItem.color = Color((uint16_t)application_information.icon_color);

        auto icon = std::make_shared<MenuBitmap>(application_information.bitmap_data);
        gridItem.bitmap = &icon->bitmap;

        gridItem.on_select = [&nav, icon, filePath = std::move(filePath)]() {
            (void)icon;  // Own the icon until this menu item is destroyed.
            if (!run_standalone_app(nav, filePath)) {
                nav.display_modal("App unavailable", "Check the SD card and\nreplace the .ppmp file\nin APPS.");
            }
        };

        gridItem.desired_position = -1;  // No desired position support for standalone apps yet

        external_apps.push_back(std::move(gridItem));
    }

    return external_apps;
}

/* static */ bool ExternalItemsMenuLoader::run_external_app(ui::NavigationView& nav, const std::string& app_name) {
    if (app_name.empty())
        return false;
    for (const unsigned char c : app_name) {
        if (c == 0 || c == '/' || c == '\\')
            return false;
    }

    File app;
    uint32_t checksum{0};

    auto openError = app.open(external_app_path(app_name));
    if (openError)
        return false;

    application_information_t application_information = {};
    constexpr auto region = portapack::memory::map::m4_code;
    constexpr size_t checksum_size = sizeof(uint32_t);
    const auto file_size = app.size();

    if (file_size < sizeof(application_information) + checksum_size ||
        file_size > region.size() + checksum_size ||
        file_size % checksum_size != 0)
        return false;
    if (!read_image_exact(app, &application_information, sizeof(application_information)) ||
        application_information.header_version != CURRENT_HEADER_VERSION ||
        application_information.app_version != VERSION_MD5)
        return false;

    // The last word is a file checksum, never part of the executable image.
    // Bundled PPMA files store M0 code first, followed by M4 code; at runtime
    // M4 goes at the start of m4_code and M0 immediately after it.
    const size_t image_size = file_size - checksum_size;
    const size_t offset = application_information.m4_app_offset;
    const size_t app_size = offset ? offset : image_size;
    if (app_size < sizeof(application_information) || app_size > image_size ||
        app_size % checksum_size != 0 ||
        (offset && offset == image_size))
        return false;

    const size_t baseband_size = image_size - app_size;
    if (static_cast<bool>(application_information.m4_app_tag) != (baseband_size != 0))
        return false;

    const auto app_address = region.base() + baseband_size;
    const auto entry = reinterpret_cast<uintptr_t>(application_information.externalAppEntry);
    if (reinterpret_cast<uintptr_t>(application_information.memory_location) != app_address ||
        !(entry & 1) || (entry & ~uintptr_t{1}) < app_address + sizeof(application_information) ||
        (entry & ~uintptr_t{1}) >= app_address + app_size)
        return false;

    if (!app.seek(0))
        return false;
    // Invalidate before writing m4_code so a partial read or checksum mismatch
    // never leaves a stale M4 tag cached.
    m4_invalidate_code_cache();
    if (!read_image_exact(app, reinterpret_cast<void*>(app_address), app_size))
        return false;
    checksum = simple_checksum(app_address, app_size);

    uint32_t baseband_checksum = 0;
    if (baseband_size) {
        if (!read_image_exact(app, reinterpret_cast<void*>(region.base()), baseband_size))
            return false;
        baseband_checksum = simple_checksum(region.base(), baseband_size);
    }

    uint32_t file_checksum;
    if (!read_image_exact(app, &file_checksum, checksum_size) ||
        checksum + baseband_checksum + file_checksum != EXT_APP_EXPECTED_CHECKSUM)
        return false;

    if (baseband_size) {
        bundled_app_name = app_name;
        bundled_offset = offset;
        bundled_size = baseband_size;
        bundled_checksum = baseband_checksum;
        m4_set_bundled_reloader(reload_bundled_baseband, application_information.m4_app_tag, baseband_size);
    } else {
        m4_set_bundled_reloader(nullptr);
        bundled_app_name.clear();
    }

    application_information.externalAppEntry(nav);
    return true;
}

// TODO: implement baseband image support
/* static */ bool ExternalItemsMenuLoader::run_standalone_app(ui::NavigationView& nav, std::filesystem::path filePath) {
    File app;

    auto openError = app.open(filePath);
    if (openError)
        return false;

    auto app_image = reinterpret_cast<uint8_t*>(portapack::memory::map::local_sram_0.base());

    const auto size = app.size();
    if (size > 64 * 1024 || !read_image_exact(app, app_image, size))
        return false;
    return run_module_app(nav, app_image, size);
}

/* static */ bool ExternalItemsMenuLoader::run_module_app(ui::NavigationView& nav, uint8_t* app_image, size_t app_size) {
    // Recheck after the read. A menu entry can outlive a card or module swap.
    using Info = standalone_application_information_t;
    if (!app_image || app_size < offsetof(Info, initialize))
        return false;
    const auto& info = *reinterpret_cast<const Info*>(app_image);
    if (!valid_standalone_metadata(info.header_version, info.app_name, info.menu_location, app_size))
        return false;

    constexpr uint32_t link_base = 0xADB10000;
    const size_t header = info.header_version == 1 ? offsetof(Info, PaintViewMirror) : sizeof(Info);
    // Every callback invoked by StandaloneView must be a Thumb address in
    // this image. Data pointers can refer to BSS beyond the file itself.
    auto* words = reinterpret_cast<uint32_t*>(app_image);
    for (size_t i = offsetof(Info, initialize) / 4; i < header / 4; ++i) {
        const auto offset = words[i] - link_base;
        if (!(offset & 1) || offset < header || offset >= app_size)
            return false;
    }

    for (size_t i = 0; i < app_size / 4; ++i) {
        const uint32_t offset = words[i] - link_base;
        if (offset < 64 * 1024)
            words[i] = reinterpret_cast<uintptr_t>(app_image) + offset;
    }

    nav.push<StandaloneView>(app_image);
    return true;
}

}  // namespace ui
