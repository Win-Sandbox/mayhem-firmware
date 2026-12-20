#include "ui_external_items_menu_loader.hpp"

#include "sd_card.hpp"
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

}  // namespace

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

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppma")) {
        if (!std::filesystem::is_regular_file(entry.status()))
            continue;
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        application_information_t application_information = {};

        const auto file_size = app.size();
        if (file_size < sizeof(application_information) + sizeof(uint32_t) ||
            file_size > portapack::memory::map::m4_code.size() + sizeof(uint32_t) ||
            file_size % sizeof(uint32_t) != 0 ||
            !read_image_exact(app, &application_information, sizeof(application_information)) ||
            !valid_menu_name(application_information.app_name, application_information.menu_location))
            continue;

        if (application_information.header_version != CURRENT_HEADER_VERSION)
            continue;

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
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        standalone_application_information_t application_information = {};

        if (!read_image_exact(app, &application_information, offsetof(standalone_application_information_t, initialize)) ||
            !valid_standalone_metadata(application_information.header_version, application_information.app_name,
                                       application_information.menu_location, app.size()))
            continue;

        const auto appshortname = filename.stem().string();
        AppInfoConsole appInfoConsole = {appshortname.c_str(), reinterpret_cast<char*>(&application_information.app_name[0]), application_information.menu_location};
        callback(appInfoConsole);
    }
}

/* static */ std::vector<ExternalItemsMenuLoader::GridItemEx> ExternalItemsMenuLoader::load_external_items(app_location_t app_location, NavigationView& nav) {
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

                if (appInfo->menu_location != app_location) {
                    continue;
                }

                if (!valid_standalone_metadata(appInfo->header_version, appInfo->app_name, appInfo->menu_location, appInfo->binary_size))
                    continue;

                GridItemEx gridItem = {};
                gridItem.text = reinterpret_cast<char*>(&appInfo->app_name[0]);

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

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppma")) {
        if (!std::filesystem::is_regular_file(entry.status()))
            continue;
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        application_information_t application_information = {};

        const auto file_size = app.size();
        if (file_size < sizeof(application_information) + sizeof(uint32_t) ||
            file_size > portapack::memory::map::m4_code.size() + sizeof(uint32_t) ||
            file_size % sizeof(uint32_t) != 0 ||
            !read_image_exact(app, &application_information, sizeof(application_information)) ||
            !valid_menu_name(application_information.app_name, application_information.menu_location))
            continue;

        if (application_information.menu_location != app_location)
            continue;

        if (application_information.header_version != CURRENT_HEADER_VERSION)
            continue;

        bool versionMatches = VERSION_MD5 == application_information.app_version;

        GridItemEx gridItem = {};
        gridItem.text = reinterpret_cast<char*>(&application_information.app_name[0]);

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
        const auto filename = entry.path();
        auto filePath = apps_dir / filename;
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        standalone_application_information_t application_information = {};

        if (!read_image_exact(app, &application_information, offsetof(standalone_application_information_t, initialize)) ||
            !valid_standalone_metadata(application_information.header_version, application_information.app_name,
                                       application_information.menu_location, app.size()))
            continue;

        if (application_information.menu_location != app_location)
            continue;

        GridItemEx gridItem = {};
        gridItem.text = reinterpret_cast<char*>(&application_information.app_name[0]);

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
