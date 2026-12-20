/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2024 u-foka
 * Copyright (C) 2024 zxkmm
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

#include "ui_navigation.hpp"

#include "event_m0.hpp"
#include "portapack_persistent_memory.hpp"
#include "lcd_tuning_file.hpp"
#include "portapack_shared_memory.hpp"
#include "portapack.hpp"

#include "ui_about_simple.hpp"
#include "ui_btle_rx.hpp"
#include "ui_debug.hpp"
#include "ui_encoders.hpp"
#include "ui_fileman.hpp"
#include "ui_flash_utility.hpp"
#include "ui_font_fixed_5x8.hpp"
#include "ui_font_fixed_8x16.hpp"
#include "ui_nx_splash.hpp"
#include "ui_panels.hpp"
#include "ui_app_menu.hpp"
#include "ui_freqman.hpp"
#include "ui_iq_trim.hpp"
#include "ui_looking_glass_app.hpp"
#include "ui_mictx.hpp"

#include "ui_playlist.hpp"
#include "ui_rds.hpp"
#include "ui_recon.hpp"
#include "ui_search.hpp"
#include "ui_settings.hpp"
#include "ui_textentry.hpp"
#include "ui_sonde.hpp"
#include "ui_ss_viewer.hpp"
// #include "ui_test.hpp"
#include "ui_text_editor.hpp"
#include "ui_touchtunes.hpp"
#include "ui_weatherstation.hpp"
#include "ui_subghzd.hpp"
#include "ui_battinfo.hpp"
#include "ui_external_items_menu_loader.hpp"

#include "analog_audio_app.hpp"
#include "ble_rx_app.hpp"
#include "ble_tx_app.hpp"
#include "capture_app.hpp"
#include "pocsag_app.hpp"

#if FLASH_TIER >= 1
// These are for portarf
#include "external/adsbrx/ui_adsb_rx.hpp"
#include "external/aprs_rx/ui_aprs_rx.hpp"
#include "external/ais_rx/ais_app.hpp"
#include "external/odid_rx/odid_app.hpp"
#include "external/flippertx/ui_flippertx.hpp"
#endif

#if FLASH_TIER >= 2
// For hackrf PRO
#include "external/analogtv/analog_tv_app.hpp"
#include "external/protoview/ui_protoview.hpp"
#endif

#include "core_control.hpp"
#ifdef H4_SD_RX
#include "baseband_api.hpp"
#endif
#include "file.hpp"
#include "file_reader.hpp"
#include "png_writer.hpp"
#include "file_path.hpp"
#include "ff.h"

#include "i2cdev_max17055.hpp"

#include <algorithm>
#include <locale>
#include <codecvt>
#include <iterator>
#include <string_view>

using portapack::receiver_model;
using portapack::transmitter_model;

namespace pmem = portapack::persistent_memory;

namespace ui {

#ifdef H4_SD_RX
static std::unique_ptr<View> sd_baseband_unavailable_modal(NavigationView& nav) {
    return std::make_unique<ModalMessageView>(nav, "Baseband unavailable", "Check SD card and copy\nthe matching BASEBAND\nfolder. Then try again.", INFO, nullptr);
}

static bool sd_basebands_ready(const portapack::spi_flash::image_tag_t* tags, size_t count) {
    if (baseband::is_image_running())
        return false;
    m4_set_bundled_reloader(nullptr);
    for (size_t i = 0; i < count; ++i) {
        if (!m4_sd_image_present(tags[i]))
            return false;
    }
    return true;
}

template <typename T>
static std::unique_ptr<View> launch_sd_app(NavigationView& nav, portapack::spi_flash::image_tag_t tag) {
    if (!m4_prepare_sd_image(tag))
        return sd_baseband_unavailable_modal(nav);
    return std::make_unique<T>(nav);
}

template <typename T, size_t N>
static std::unique_ptr<View> launch_sd_multi_app(NavigationView& nav, const portapack::spi_flash::image_tag_t (&tags)[N]) {
    if (!sd_basebands_ready(tags, N))
        return sd_baseband_unavailable_modal(nav);
    return std::make_unique<T>(nav);
}

#define H4_SD_SINGLE_APP_FACTORY(ViewType, Tag)                                       \
    template <>                                                                       \
    std::unique_ptr<View> ViewFactory<ViewType>::produce(NavigationView& nav) const { \
        return launch_sd_app<ViewType>(nav, portapack::spi_flash::Tag);               \
    }

H4_SD_SINGLE_APP_FACTORY(CaptureAppView, image_tag_capture)
H4_SD_SINGLE_APP_FACTORY(PlaylistView, image_tag_replay)
H4_SD_SINGLE_APP_FACTORY(GlassView, image_tag_wideband_spectrum)
H4_SD_SINGLE_APP_FACTORY(BLERxView, image_tag_btle_rx)
H4_SD_SINGLE_APP_FACTORY(POCSAGAppView, image_tag_pocsag2)
H4_SD_SINGLE_APP_FACTORY(SondeView, image_tag_sonde)
H4_SD_SINGLE_APP_FACTORY(SearchView, image_tag_wideband_spectrum)
H4_SD_SINGLE_APP_FACTORY(SubGhzDView, image_tag_subghzd)
H4_SD_SINGLE_APP_FACTORY(WeatherView, image_tag_weather)
H4_SD_SINGLE_APP_FACTORY(BLETxView, image_tag_btle_tx)
H4_SD_SINGLE_APP_FACTORY(EncodersView, image_tag_ook)
H4_SD_SINGLE_APP_FACTORY(RDSView, image_tag_rds)
H4_SD_SINGLE_APP_FACTORY(TouchTunesView, image_tag_ook)
#undef H4_SD_SINGLE_APP_FACTORY

template <>
std::unique_ptr<View> ViewFactory<AnalogAudioView>::produce(NavigationView& nav) const {
    static constexpr portapack::spi_flash::image_tag_t tags[] = {
        portapack::spi_flash::image_tag_wideband_spectrum,
        portapack::spi_flash::image_tag_am_audio,
        portapack::spi_flash::image_tag_nfm_audio,
        portapack::spi_flash::image_tag_wfm_audio,
    };
    return launch_sd_multi_app<AnalogAudioView>(nav, tags);
}

template <>
std::unique_ptr<View> ViewFactory<ReconView>::produce(NavigationView& nav) const {
    static constexpr portapack::spi_flash::image_tag_t tags[] = {
        portapack::spi_flash::image_tag_am_audio,
        portapack::spi_flash::image_tag_nfm_audio,
        portapack::spi_flash::image_tag_wfm_audio,
        portapack::spi_flash::image_tag_capture,
        portapack::spi_flash::image_tag_replay,
    };
    return launch_sd_multi_app<ReconView>(nav, tags);
}

template <>
std::unique_ptr<View> ViewFactory<MicTXView>::produce(NavigationView& nav) const {
    static constexpr portapack::spi_flash::image_tag_t tags[] = {
        portapack::spi_flash::image_tag_mic_tx,
        portapack::spi_flash::image_tag_am_audio,
        portapack::spi_flash::image_tag_nfm_audio,
        portapack::spi_flash::image_tag_wfm_audio,
    };
    return launch_sd_multi_app<MicTXView>(nav, tags);
}
#endif

// Match validated header names so renaming a file or changing FAT case has
// no effect. System menus retain their original meaning even on collisions.
AppCategory app_category(app_location_t location, const char* name) {
    using C = AppCategory;
    switch (location) {
        case SETTINGS:
            return C::Settings;
        case DEBUG:
            return C::Debug;
        case GAMES:
            return C::Games;
        default:
            break;
    }
    static constexpr struct {
        const char* name;
        C category;
    } routes[] = {
        {"ADS-B", C::Aviation},
        {"ACARS", C::Aviation},
        {"VDL2 RX", C::Aviation},
        {"VOR RX", C::Aviation},
        {"UAT RX", C::Aviation},
        {"SELCAL RX", C::Aviation},
        {"Drone RID", C::Aviation},
        {"FPV DETECT", C::Aviation},
        {"ADSB-TX", C::Aviation},
        {"VOR TX", C::Aviation},

        {"AIS", C::Maritime},
        {"AIS Boats", C::Maritime},
        {"EPIRB RX", C::Maritime},
        {"EPIRB TX", C::Maritime},
        {"WeFax", C::Maritime},

        {"Weather", C::Weather},
        {"Radiosnde", C::Weather},
        {"Horus", C::Weather},
        {"NOAA APT", C::Weather},
        {"SAME TX", C::Weather},
        {"GPSSim", C::Weather},

        {"Audio", C::Broadcast},
        {"Radio", C::Broadcast},
        {"DAB+ RX", C::Broadcast},
        {"RDS", C::Broadcast},
        {"RDS RX", C::Broadcast},
        {"Analog TV", C::Broadcast},
        {"SubCar", C::Broadcast},
        {"gfxEQ", C::Broadcast},
        {"Soundbrd", C::Broadcast},
        {"Mic", C::Broadcast},

        {"APRS", C::Amateur},
        {"APRS TX", C::Amateur},
        {"FT8", C::Amateur},
        {"WSPR", C::Amateur},
        {"Morse", C::Amateur},
        {"Morse TX", C::Amateur},
        {"RTTY", C::Amateur},
        {"SSTV", C::Amateur},
        {"SSTV RX", C::Amateur},
        {"Fox hunt", C::Amateur},
        {"KISS TNC", C::Amateur},
        {"CW Studio", C::Amateur},

        {"POCSAG", C::Messaging},
        {"POCSG TX", C::Messaging},
        {"FLEX RX", C::Messaging},
        {"FLEX TX", C::Messaging},
        {"2-Tone RX", C::Messaging},
        {"2-Tone TX", C::Messaging},
        {"AFSK", C::Messaging},
        {"SubGhz Chat", C::Messaging},
        {"File Share", C::Messaging},
        {"Tetra", C::Messaging},
        {"P25 TX", C::Messaging},
        {"MDC-1200 TX", C::Messaging},
        {"BurgerPgr", C::Messaging},
        {"BHT TX", C::Messaging},
        {"CVS Spam", C::Messaging},

        {"BLE Rx", C::Devices},
        {"BLE Tx", C::Devices},
        {"SubGhzD", C::Devices},
        {"TPMS RX", C::Devices},
        {"TPMS TX", C::Devices},
        {"ERT Meter", C::Devices},
        {"WMBus RX", C::Devices},
        {"NRF", C::Devices},
        {"Remote", C::Devices},
        {"OOK", C::Devices},
        {"OOKEditor", C::Devices},
        {"TouchTune", C::Devices},
        {"FlipperTx", C::Devices},
        {"Keyfob", C::Devices},
        {"LGE", C::Devices},
        {"Security+", C::Devices},
        {"TEDI/LCR", C::Devices},
        {"KeeLoq TX", C::Devices},
        {"Adult Toys", C::Devices},
        {"BLESpam", C::Devices},
        {"OOKBrute", C::Devices},

        {"Recon", C::Spectrum},
        {"Search", C::Spectrum},
        {"Looking Glass", C::Spectrum},
        {"Scanner", C::Spectrum},
        {"Spectrum", C::Spectrum},
        {"Level", C::Spectrum},
        {"SigHunter", C::Spectrum},
        {"ProtoView", C::Spectrum},
        {"Detector", C::Spectrum},
        {"Time Sink", C::Spectrum},
        {"LTE Scan", C::Spectrum},
        {"GSM Scan", C::Spectrum},
        {"Signal gen", C::Spectrum},
        {"S.Painter", C::Spectrum},
        {"Hopper", C::Spectrum},
        {"Jammer", C::Spectrum},

        {"Capture", C::Recordings},
        {"Replay", C::Recordings},
        {"IQ Trim", C::Recordings},
        {"PlaylistEdit", C::Recordings},
        {"WAV Viewer", C::Recordings},
    };
    for (const auto& route : routes)
        if (strcmp(route.name, name) == 0) return route.category;

    // Uncategorised third-party apps (including HOME) remain reachable here.
    return C::Utilities;
}

const char* app_mode(app_location_t location, const char* name) {
    switch (location) {
        case RX:
            return "RX";
        case TX:
            return "TX";
        case TRX:
            return "TRX";
        case HOME:
            if (strcmp(name, "Replay") == 0 || strcmp(name, "Remote") == 0) return "TX";
            if (strcmp(name, "Recon") == 0 || strcmp(name, "Capture") == 0 || strcmp(name, "Looking Glass") == 0) return "RX";
            break;
        default:
            break;
    }
    return nullptr;
}

namespace {
class CategoryMenuView final : public BtnGridView {
   public:
    CategoryMenuView(NavigationView& nav, AppCategory category, std::string_view name)
        : BtnGridView{nav, Layout::Category}, category_{category}, name_{name} {}
    std::string title() const override { return std::string{name_}; }

   private:
    const AppCategory category_;
    const std::string_view name_;
    void on_populate() override;
};

class CategoryFactory final : public ViewFactoryBase {
   public:
    CategoryFactory(AppCategory category, const char* name)
        : category_{category}, name_{name} {}
    std::unique_ptr<View> produce(NavigationView& nav) const override {
        return std::make_unique<CategoryMenuView>(nav, category_, name_);
    }

   private:
    const AppCategory category_;
    const std::string_view name_;
};

AppInfo folder(AppCategory category, const char* name, const char* hint, const Bitmap& icon) {
    return {nullptr, name, HOME, Color::cyan(), &icon, new CategoryFactory(category, name), hint};
}
}  // namespace

// TODO(u-foka): Check consistency of command names (where we add rx/tx postfix)
const NavigationView::AppList NavigationView::appList = {
    /* HOME ******************************************************************/
    folder(AppCategory::Aviation, "Aviation", "ADS-B / ACARS", bitmap_icon_adsb),
    folder(AppCategory::Maritime, "Maritime", "AIS / EPIRB", bitmap_icon_ais),
    folder(AppCategory::Weather, "Space & WX", "NOAA / SONDE", bitmap_icon_sonde),
    folder(AppCategory::Broadcast, "Broadcast", "AM / FM / TV", bitmap_icon_speaker),
    folder(AppCategory::Amateur, "Ham Radio", "APRS / FT8", bitmap_icon_aprs),
    folder(AppCategory::Messaging, "Messaging", "PAGER / CHAT", bitmap_icon_pocsag),
    folder(AppCategory::Devices, "Devices", "BLE / SENSORS", bitmap_icon_btle),
    // AppManager keys hidden items by name. Keep the Spectrum app separate.
    folder(AppCategory::Spectrum, "RF Tools", "SCAN / RECON", bitmap_icon_scanner),
    folder(AppCategory::Recordings, "Recordings", "IQ / REPLAY", bitmap_icon_file_iq),
    folder(AppCategory::Utilities, "Utilities", "FILES / HACKRF", bitmap_icon_utilities),
    folder(AppCategory::Games, "Games", "ARCADE / LOGIC", bitmap_icon_games),
    {nullptr, "Settings", HOME, Color::cyan(), &bitmap_icon_setup, new ViewFactory<SettingsMenuView>(), "UI / SYSTEM"},
    // Preserve the original command IDs and locations for serial and autostart.
    {"recon", "Recon", HOME, Color::green(), &bitmap_icon_scanner, new ViewFactory<ReconView>()},
    {"capture", "Capture", HOME, Color::red(), &bitmap_icon_capture, new ViewFactory<CaptureAppView>()},
    {"replay", "Replay", HOME, Color::green(), &bitmap_play, new ViewFactory<PlaylistView>()},
    {"lookingglass", "Looking Glass", HOME, Color::green(), &bitmap_icon_looking, new ViewFactory<GlassView>()},
    /* RX ********************************************************************/
    {"audio", "Audio", RX, Color::green(), &bitmap_icon_speaker, new ViewFactory<AnalogAudioView>()},
#if FLASH_TIER >= 1
    {"adsbrx", "ADS-B", RX, Color::green(), &bitmap_icon_adsb, new ViewFactory<ui::external_app::adsbrx::ADSBRxView>()},
    {"aprsrx", "APRS", RX, Color::green(), &bitmap_icon_aprs, new ViewFactory<ui::external_app::aprs_rx::APRSRXView>()},
    {"aisrx", "AIS", RX, Color::green(), &bitmap_icon_ais, new ViewFactory<ui::external_app::ais_rx::AISAppView>()},
    {"odidrx", "Drone RID", RX, Color::cyan(), &bitmap_icon_drone, new ViewFactory<ui::external_app::odid_rx::ODIDAppView>()},
#endif
#if FLASH_TIER >= 2
    {"analogtv", "Analog TV", RX, Color::yellow(), &bitmap_icon_sstv, new ViewFactory<ui::external_app::analogtv::AnalogTvView>()},
    {"protoview", "ProtoView", RX, Color::yellow(), &bitmap_icon_remote, new ViewFactory<ui::external_app::protoview::ProtoView>()},
#endif
    {"blerx", "BLE Rx", RX, Color::green(), &bitmap_icon_btle, new ViewFactory<BLERxView>()},
    {"pocsag", "POCSAG", RX, Color::green(), &bitmap_icon_pocsag, new ViewFactory<POCSAGAppView>()},
    {"radiosonde", "Radiosnde", RX, Color::green(), &bitmap_icon_sonde, new ViewFactory<SondeView>()},
    {"search", "Search", RX, Color::yellow(), &bitmap_icon_search, new ViewFactory<SearchView>()},
    {"subghzd", "SubGhzD", RX, Color::yellow(), &bitmap_icon_remote, new ViewFactory<SubGhzDView>()},
    {"weather", "Weather", RX, Color::green(), &bitmap_icon_thermometer, new ViewFactory<WeatherView>()},
    /* TX ********************************************************************/
    {"bletx", "BLE Tx", TX, ui::Color::green(), &bitmap_icon_btle, new ViewFactory<BLETxView>()},
    {"ooktx", "OOK", TX, ui::Color::yellow(), &bitmap_icon_remote, new ViewFactory<EncodersView>()},
    {"rdstx", "RDS", TX, ui::Color::green(), &bitmap_icon_rds, new ViewFactory<RDSView>()},
    {"touchtune", "TouchTune", TX, ui::Color::green(), &bitmap_icon_touchtunes, new ViewFactory<TouchTunesView>()},
#if FLASH_TIER >= 1
    {"flippertx", "FlipperTx", TX, Color::yellow(), &bitmap_icon_remote, new ViewFactory<ui::external_app::flippertx::FlipperTxView>()},
#endif
#if FLASH_TIER >= 2

#endif
    /* TRX ********************************************************************/
    {"microphone", "Mic", TRX, Color::green(), &bitmap_icon_microphone, new ViewFactory<MicTXView>()},
    /* UTILITIES *************************************************************/
    {"filemanager", "File Manager", UTILITIES, Color::green(), &bitmap_icon_dir, new ViewFactory<FileManagerView>()},
    {"freqman", "Freq. Manager", UTILITIES, Color::green(), &bitmap_icon_freqman, new ViewFactory<FrequencyManagerView>()},
    {"iqtrim", "IQ Trim", UTILITIES, Color::orange(), &bitmap_icon_trim, new ViewFactory<IQTrimView>()},
    {"notepad", "Notepad", UTILITIES, Color::dark_cyan(), &bitmap_icon_notepad, new ViewFactory<TextEditorView>()},
    {nullptr, "Debug", UTILITIES, Color::light_grey(), &bitmap_icon_debug, new ViewFactory<DebugMenuView>()},
    //{"testapp", "Test App", UTILITIES, Color::dark_grey(), nullptr, new ViewFactory<TestView>()},
    // Dangerous apps.
    {nullptr, "Flash Utility", UTILITIES, Color::red(), &bitmap_icon_peripherals_details, new ViewFactory<FlashUtilityView>()},
};

bool NavigationView::StartAppByName(const char* name) {
    if (!name || !*name) return false;
    for (const auto& app : appList) {
        if (app.id != nullptr && strcmp(app.id, name) == 0) {
            home(false);
            push_view(app.viewFactory->produce(*this));
            return true;
        }
    }
    return false;
}

/* App search ***********************************************************/

void NavigationView::start_app_search() {
    app_search_query_.clear();
    app_search_committed_ = false;

    // Reuse the shared keyboard view; it is destroyed as soon as the user
    // confirms or cancels, so no search UI ever lingers in RAM.
    text_prompt(*this, app_search_query_, 20, ENTER_KEYBOARD_MODE_ALPHA,
                [this](std::string& query) {
                    // Runs while the keyboard is still alive: only record that a
                    // query was confirmed; results are built once it has popped.
                    app_search_committed_ = !query.empty();
                });

    // Defer building/showing the results until the keyboard view has popped.
    set_on_pop([this]() { open_app_search_results(); });
}

void NavigationView::open_app_search_results() {
    if (!app_search_committed_)
        return;  // user cancelled with Back, or the query was empty
    app_search_committed_ = false;

    std::vector<AppSearchEntry> matches;

    auto& query = app_search_query_;
    app_menu::normalize(query);
    if (query.empty()) return;

    // Internal apps: match the label and the stable command ID.
    for (const auto& app : appList) {
        if (app.displayName != nullptr && app.viewFactory != nullptr &&
            (app_menu::name_contains(app.displayName, query) || app_menu::name_contains(app.id, query)))
            matches.push_back({app.displayName, app.viewFactory, {}, app_mode(app.menuLocation, app.displayName)});
    }

    // External (.ppma) and standalone (.ppmp) apps on the SD card. The
    // enumerator hands back pointers to short-lived buffers, so the names are
    // copied into owned strings here. Match on both the friendly name and the
    // file (call) name. module_included=false: PPmod apps can't be launched by
    // path, so they're intentionally excluded.
    ExternalItemsMenuLoader::load_all_external_items_callback(
        [&query, &matches](AppInfoConsole& info) {
            if (app_menu::name_contains(info.appFriendlyName, query) ||
                app_menu::name_contains(info.appCallName, query))
                matches.push_back({info.appFriendlyName, nullptr, info.appCallName, app_mode(info.appLocation, info.appFriendlyName), info.standalone});
        },
        false);

    if (matches.empty()) {
        display_modal("Search", "No matching app found.");
        return;
    }

    push<AppSearchResultsView>(std::move(matches));
}

void NavigationView::launch_search_entry(ViewFactoryBase* factory, std::string call_name, bool standalone) {
    // Same close-then-open contract as StartAppByName: drop the search UI
    // (freeing the results view and the very button that called us) before
    // starting the target, so only one app is ever resident. Everything used
    // below is a by-value argument or this resident NavigationView.
    home(false);

    if (factory != nullptr) {
        push_view(factory->produce(*this));
        return;
    }

    // Never fall through to a different app with the same filename stem.
    if (standalone) {
        if (ExternalItemsMenuLoader::run_standalone_app(*this, apps_dir / std::filesystem::path{call_name + ".ppmp"}))
            return;
    } else if (ExternalItemsMenuLoader::run_external_app(*this, call_name)) {
        return;
    }

    display_modal("Search", "Failed to start:\n" + call_name);
}

/* Bar and dialog chrome helpers *****************************************/

namespace {

// TX state currently shown by the title bar. SystemView::paint_overlay()
// compares it with TransmitterModel every frame and dirties the bar on change.
bool tx_shown{false};
bool rx_shown{false};

// The rules are the last child of their bar, so they are painted over the
// opaque icon and text cells. SystemView::paint_overlay() dirties them when
// another child of the bar is about to repaint.
class TitleBarRule : public Widget {
   public:
    void paint(Painter& painter) override {
        const auto& chrome = Theme::chrome();
        const Rect r = screen_rect();
        painter.fill_rectangle(r, tx_shown ? chrome.alert : chrome.border);
        if (!tx_shown)
            painter.draw_hline(r.location(), UI_POS_WIDTH(2), rx_shown ? chrome.ok : chrome.accent);
    }
};

class InfoBarRule : public Widget {
   public:
    void paint(Painter& painter) override {
        painter.fill_rectangle(screen_rect(), Theme::chrome().border);
    }
};

TitleBarRule title_rule{};
InfoBarRule info_rule{};

void keep_rule_last(View& bar, Widget& rule) {
    const auto& children = bar.children();
    if (!children.empty() && children.back() == &rule)
        return;
    bar.remove_child(&rule);
    bar.add_child(&rule);
}

// True when any visible descendant of w other than rule is due to be
// repainted. Hidden widgets are never painted, so their dirty flag never clears.
bool children_dirty(const Widget& w, const Widget& rule) {
    for (const auto child : w.children()) {
        if (child != &rule && !child->hidden() && (child->dirty() || children_dirty(*child, rule)))
            return true;
    }
    return false;
}

void set_colors(Image& image, const Color foreground, const Color background) {
    image.set_foreground(foreground);
    image.set_background(background);
}

// Search label tone, chosen once by the InformationView constructor.
SurfaceText search_tone = SurfaceText::AccentBright;

// appList is built during static initialisation, before any theme is set, so
// its plain white/grey (chrome, not app identity) colours are mapped here.
Color app_icon_color(const Color c) {
    if (c.v == Color::white().v || c.v == Color::light_grey().v)
        return Theme::chrome().text;
    if (c.v == Color::grey().v || c.v == Color::dark_grey().v)
        return Theme::chrome().text_dim;
    return c;
}

// True when lower_word (lower case) occurs in text, case-insensitive.
bool contains_nocase(std::string_view text, std::string_view lower_word) {
    if (lower_word.empty() || lower_word.size() > text.size())
        return false;
    for (size_t i = 0; i + lower_word.size() <= text.size(); ++i) {
        size_t j = 0;
        while (j < lower_word.size() && app_menu::ascii_lower(text[i + j]) == lower_word[j])
            ++j;
        if (j == lower_word.size())
            return true;
    }
    return false;
}

// Marks w and all of its descendants as painted.
void clean_tree(Widget& w) {
    w.set_clean();
    for (const auto child : w.children())
        clean_tree(*child);
}

// Marks the direct children of w dirty (notification entries paint themselves
// and their own children, so this is enough to redraw them on top).
void dirty_children(const Widget& w) {
    for (const auto child : w.children())
        child->set_dirty();
}

// True when a single visible child of layer covers all of r.
bool covered_by(const Widget& layer, const Rect r) {
    if (layer.hidden())
        return false;
    for (const auto child : layer.children()) {
        const Rect c = child->screen_rect();
        if (!child->hidden() && c.left() <= r.left() && c.top() <= r.top() && c.right() >= r.right() && c.bottom() >= r.bottom())
            return true;
    }
    return false;
}

}  // namespace

// Fills area with c except the holes (cells drawn by the caller or by child
// widgets). Holes may overlap or reach outside area; every other pixel of
// area is written exactly once.
void fill_except(Painter& painter, const Rect area, const Rect* holes, const size_t n, const Color c) {
    const int x_end = area.right();
    const int y_end = area.bottom();
    for (int y = area.top(); y < y_end;) {
        // Rows [y, y_next) are crossed by the same holes.
        int y_next = y_end;
        for (size_t i = 0; i < n; ++i) {
            const int top = holes[i].top();
            const int bottom = holes[i].bottom();
            if (top > y && top < y_next)
                y_next = top;
            if (bottom > y && bottom < y_next)
                y_next = bottom;
        }
        // Left to right: fill up to the nearest hole crossing these rows, then skip it.
        for (int x = area.left(); x < x_end;) {
            int hole_left = x_end;
            int hole_right = x_end;
            for (size_t i = 0; i < n; ++i) {
                const Rect& h = holes[i];
                if (h.top() <= y && h.bottom() > y && h.right() > x && h.left() < hole_left) {
                    hole_left = h.left();
                    hole_right = h.right();
                }
            }
            if (hole_left > x)
                painter.fill_rectangle({x, y, hole_left - x, y_next - y}, c);
            x = std::max(x, hole_right);
        }
        y = y_next;
    }
}

void paint_nx_panel(Painter& painter, const Rect r, const Color frame, const Rect* holes, const size_t n) {
    const auto& chrome = Theme::chrome();
    // Fresh corners are needed when a notification covers part of an app.
    for (int i = 0; i < 4; ++i) {
        const int x = (i & 1) ? r.right() - 3 : r.left();
        const int y = (i & 2) ? r.bottom() - 3 : r.top();
        painter.fill_rectangle({x, y, 3, 3}, chrome.canvas);
    }
    fill_except(painter, {r.left() + 1, r.top() + 1, r.width() - 2, r.height() - 2}, holes, n, chrome.surface);
    draw_rounded_frame(painter, r, frame);
}

/* StatusTray ************************************************************/

StatusTray::StatusTray(Point pos)
    : View{{pos, {0, height}}},
      pos_(pos) {
    set_focusable(false);
}

void StatusTray::add(Widget* child) {
    add_child(child);
}

void StatusTray::next_group() {
    // Empty groups share a boundary. The tray contains at most 11 controls.
    if (!children().empty()) group_starts_ |= 1U << children().size();
}

void StatusTray::update_layout() {
    int width = 0;
    int separators = 0;
    const int count = children().size();
    for (int i = 0; i < count; ++i) {
        width += children()[i]->parent_rect().width();
        if (group_starts_ & (1U << i)) ++separators;
    }
    // Reserve space for the title, then space the groups before the icons.
    const int spare = std::max(0, pos_.x() - width - 2 - 78);
    const int separator_gap = separators ? std::min(7, spare / separators) : 0;
    const int gaps = count - 1 - separators;
    const int gap = gaps > 0 ? std::min(4, (spare - separators * separator_gap) / gaps) : 0;
    int x = 0;
    for (int i = 0; i < count; ++i) {
        auto* child = children()[i];
        const auto size = child->parent_rect().size();
        if (i) x += (group_starts_ & (1U << i)) ? separator_gap : gap;
        child->set_parent_rect({{x, 0}, size});
        x += size.width();
    }
    set_parent_rect({pos_.x() - x, pos_.y(), x, height});
}

void StatusTray::clear() {
    group_starts_ = 0;
    // More efficient than 'remove_children'.
    for (auto child : children())
        child->set_parent(nullptr);
    children_.clear();
    set_parent_rect({pos_, {0, height}});
    set_dirty();
}

void StatusTray::paint(Painter& painter) {
    // Opaque controls cover their cells. Only the gaps need a background.
    const auto& c = Theme::chrome();
    const auto pos = screen_pos();
    int x = 0;
    for (size_t i = 0; i < children().size(); ++i) {
        const auto cell = children()[i]->parent_rect();
        const int gap = cell.left() - x;
        if (gap > 0) {
            painter.fill_rectangle({pos.x() + x, pos.y(), gap, height - 1}, c.surface);
            if (gap >= 5 && (group_starts_ & (1U << i)))
                painter.draw_vline({pos.x() + x + gap / 2, pos.y() + 4}, 8, c.border);
        }
        x = cell.right();
    }
}

/* SystemStatusView ******************************************************/

SystemStatusView::SystemStatusView(
    NavigationView& nav)
    : nav_(nav) {
    // Keep the rule above opaque controls, including on partial repaints.
    add_children({
        &button_back,
        &title,
        &button_title,
        &status_icons,
        &title_rule,
    });
    title_rule.set_parent_rect({0, UI_POS_HEIGHT(1) - 1, screen_width, 1});

    rtc_battery_workaround();

    // The display starts before the SD card, so panel type and tuning are applied again here.
    const bool lcd_ips_before = pmem::config_lcd_ips();
    if (pmem::should_use_sdcard_for_pmem()) {
        pmem::load_persistent_settings_from_file();
    }

    // main() applied the theme from backup RAM; the SD copy may differ. Nothing
    // built so far keeps a theme Style pointer (members here only copy colours,
    // title gets its style below), so switching now leaves nothing dangling.
    const uint8_t theme_id = pmem::ui_theme_id();
    if (theme_id < Theme::MAX && theme_id != Theme::id())
        Theme::SetTheme(static_cast<Theme::ThemeId>(theme_id));

    lcd_tuning_file::apply(pmem::config_lcd_ips() != lcd_ips_before);

    // configure CLKOUT per pmem setting
    portapack::clock_manager.enable_clock_output(pmem::clkout_enabled());

    // force apply of selected sdcard speed override at UI startup
    pmem::set_config_sdcard_high_speed_io(pmem::config_sdcard_high_speed_io(), false);

    button_back.id = -1;  // Special ID used by FocusManager
    title.set_style(Theme::title_style());

    button_back.on_select = [this](ImageButton&) {
        if (pmem::should_use_sdcard_for_pmem()) {
            pmem::save_persistent_settings_to_file();
        }
        if (this->on_back)
            this->on_back();
    };

    button_title.on_select = [this](ImageButton&) {
        this->on_title();
    };

    button_converter.on_select = [this](ImageButton&) {
        this->on_converter();
    };

    toggle_speaker.on_change = [this](bool v) {
        pmem::set_config_speaker_disable(v);
        audio::output::update_audio_mute();
        refresh();
    };

    toggle_mute.on_change = [this](bool v) {
        pmem::set_config_audio_mute(v);
        audio::output::update_audio_mute();
        refresh();
    };

    toggle_stealth.on_change = [this, &nav](bool v) {
        pmem::set_stealth_mode(v);
        if (nav.is_valid() && v) {
            nav.display_modal(
                "Stealth",
                "You just enabled stealth mode.\n"
                "When you transmit,\n"
                "screen will turn off;\n");
        }
        refresh();
    };

    battery_icon.on_select = [this]() { on_battery_details(); };
    battery_text.on_select = [this]() { on_battery_details(); };

    button_bias_tee.on_select = [this](ImageButton&) {
        this->on_bias_tee();
    };

    button_camera.on_select = [this](ImageButton&) {
        this->on_camera();
    };

    button_sleep.on_select = [this](ImageButton&) {
        DisplaySleepMessage message;
        EventDispatcher::send_message(message);
    };

    button_clock_status.on_select = [this](ImageButton&) {
        this->on_clk();
    };

    sd_card_status_view.on_select = [this](ImageButton&) {
        this->on_sd_card();
    };

    // Initialize toggle buttons
    toggle_speaker.set_value(pmem::config_speaker_disable());
    toggle_mute.set_value(pmem::config_audio_mute());
    toggle_stealth.set_value(pmem::stealth_mode());

    audio::output::stop();
    audio::output::update_audio_mute();

    refresh();
}

void SystemStatusView::on_tx_disabled() {
    if (!nav_.is_valid())
        return;

    nav_.pop();
    nav_.display_modal("Error", "RF transmit disabled.\nApplication closed.");
}

// when battery icon / text is clicked
void SystemStatusView::on_battery_details() {
    if (!nav_.is_valid()) return;
    if (batt_info_up) return;
    batt_info_up = true;
    nav_.push<BattinfoView>();
    nav_.set_on_pop([this]() {
        batt_info_up = false;
    });
}

void SystemStatusView::on_battery_data(const BatteryStateMessage* msg) {
    if (!batt_was_inited) {
        batt_was_inited = true;
        refresh();
    }

    // Check if charging state changed to charging
    static bool was_charging = false;
    if (msg->on_charger && !was_charging && pmem::ui_battery_charge_hint()) {
        // Only show charging modal when transitioning to charging state
        nav_.display_modal(
            "CHARGING",
            "Enter deep sleep? \n \nExit: Press reset button. \n \nRX LED: Charging. \nTX LED: Charging error. \nLEDs OFF: Charge complete.",
            YESNO,
            [this](bool deepsleep) {
                if (deepsleep) {
                    EventDispatcher::charge_deep_sleep(true);
                }
            });
    }
    was_charging = msg->on_charger;

    if (!pmem::ui_hide_numeric_battery()) {
        battery_text.set_battery(msg->valid_mask, msg->percent, msg->on_charger, msg->battMayChanged);
    }
    if (!pmem::ui_hide_battery_icon()) {
        battery_icon.set_battery(msg->valid_mask, msg->percent, msg->on_charger, msg->battMayChanged);
    }
}

void SystemStatusView::refresh() {
    // NB: Order of insertion is the display order Left->Right.
    // TODO: Might be better to support hide and only add once.
    status_icons.clear();
    if (!pmem::ui_hide_camera()) status_icons.add(&button_camera);
    if (!pmem::ui_hide_sleep()) status_icons.add(&button_sleep);
    if (!pmem::ui_hide_stealth()) status_icons.add(&toggle_stealth);
    status_icons.next_group();
    if (!pmem::ui_hide_converter()) status_icons.add(&button_converter);
    if (!pmem::ui_hide_bias_tee()) status_icons.add(&button_bias_tee);
    if (!pmem::ui_hide_clock()) status_icons.add(&button_clock_status);
    status_icons.next_group();
    if (!pmem::ui_hide_mute()) status_icons.add(&toggle_mute);

    // Display "Disable speaker" icon only if AK4951 Codec which has separate speaker/headphone control
    if (audio::speaker_disable_supported() && !pmem::ui_hide_speaker()) status_icons.add(&toggle_speaker);

    status_icons.next_group();
    if (battery::BatteryManagement::isDetected()) {
        batt_was_inited = true;
        if (!pmem::ui_hide_battery_icon()) {
            status_icons.add(&battery_icon);
        };
        if (!pmem::ui_hide_numeric_battery()) {
            status_icons.add(&battery_text);
        }
    }

    if (!pmem::ui_hide_sd_card()) status_icons.add(&sd_card_status_view);

    status_icons.update_layout();

    // Clock status: distinct icon per reference source (issue #3260):
    // external SMA/TCXO input, PortaPack onboard TCXO, or HackRF onboard crystal.
    const Bitmap* clk_bitmap;
    switch (portapack::clock_manager.get_reference().source) {
        case ClockManager::ReferenceSource::External:
            clk_bitmap = &bitmap_icon_clk_ext;
            break;
        case ClockManager::ReferenceSource::PortaPack:
            clk_bitmap = &bitmap_icon_clk_pp;
            break;
        default:  // Xtal: HackRF onboard crystal
            clk_bitmap = &bitmap_icon_clk_int;
            break;
    }
    button_clock_status.set_bitmap(clk_bitmap);

    // Antenna DC Bias
    button_bias_tee.set_bitmap(portapack::get_antenna_bias() ? &bitmap_icon_biast_on : &bitmap_icon_biast_off);

    // Converter
    button_converter.set_bitmap(pmem::config_updown_converter() ? &bitmap_icon_downconvert : &bitmap_icon_upconvert);

    // Icon colours are applied in paint(), which this triggers.
    set_dirty();
}

void SystemStatusView::set_back_enabled(bool new_value) {
    if (new_value) {
        add_child(&button_back);
        keep_rule_last(*this, title_rule);
    } else {
        remove_child(&button_back);
    }
}

void SystemStatusView::set_back_hidden(bool new_value) {
    button_back.hidden(new_value);
}

void SystemStatusView::set_title_image_enabled(bool new_value) {
    if (new_value) {
        add_child(&button_title);
        keep_rule_last(*this, title_rule);
    } else {
        remove_child(&button_title);
    }
}

void SystemStatusView::set_title(const std::string new_value) {
    title.set(button_title.parent() ? std::string_view{"MAYHEM"} : std::string_view{new_value}.substr(0, 32));
}

void SystemStatusView::StatusTitle::paint(Painter& painter) {
    const auto r = screen_rect();
    const Style& s = style();
    std::string_view label{text};
    const bool small = label.size() * 8 > static_cast<size_t>(r.width());
    const auto& face = small ? font::fixed_5x8 : font::fixed_8x16;
    const size_t cells = r.width() / face.char_width();
    const Point pos{r.left(), r.top() + (small ? 4 : 0)};
    if (cells < label.size() && cells >= 3) {
        painter.draw_string(pos, face, s.foreground, s.background, label.substr(0, cells - 2));
        painter.draw_string({r.left() + static_cast<int>(cells - 2) * 5, pos.y()}, face, s.foreground, s.background, "..");
    } else {
        painter.draw_string(pos, face, s.foreground, s.background, label.substr(0, cells));
    }
}

void SystemStatusView::paint(Painter& painter) {
    const auto& chrome = Theme::chrome();
    const Color surface = chrome.surface;
    const Color dim = chrome.text_dim;

    title.set_style(tx_shown ? Theme::surface_style(SurfaceText::Alert) : Theme::title_style());
    set_colors(button_back, tx_shown ? chrome.alert : chrome.accent_bright, surface);
    set_colors(button_title, tx_shown ? chrome.alert : chrome.accent, surface);
    set_colors(toggle_speaker, toggle_speaker.value() ? dim : chrome.ok, surface);
    set_colors(toggle_mute, toggle_mute.value() ? dim : chrome.ok, surface);
    set_colors(toggle_stealth, toggle_stealth.value() ? chrome.ok : dim, surface);
    set_colors(button_converter, pmem::config_converter() ? chrome.alert : dim, surface);
    set_colors(button_bias_tee, portapack::get_antenna_bias() ? chrome.alert : dim, surface);
    set_colors(button_clock_status, pmem::clkout_enabled() ? chrome.ok : dim, surface);
    set_colors(button_camera, dim, surface);
    set_colors(button_sleep, dim, surface);

    const Rect r = screen_rect();
    if (title_rule.parent_rect().width() != r.width())
        title_rule.set_parent_rect({0, r.height() - 1, r.width(), 1});
    const int end = status_icons.parent_rect().left();
    painter.fill_rectangle({r.left(), r.top(), end, r.height() - 1}, surface);
    if (end < r.width())
        painter.draw_vline({r.left() + end - 4, r.top() + 3}, 10, chrome.border);

    // The title is also a touch target. Never let a late-added Back button
    // intercept a tap on the first tray icon when the battery appears.
    const int hit_width = end;
    if (button_back.parent_rect().width() != hit_width)
        button_back.set_parent_rect({0, 0, hit_width, 16});
    if (button_title.parent_rect().width() != hit_width - 2)
        button_title.set_parent_rect({2, 0, hit_width - 2, 16});

    int left = 20;
    if (tx_shown || rx_shown) {
        // TX takes priority if the two models overlap during a transition.
        const auto ink = tx_shown ? chrome.alert : chrome.ok;
        painter.fill_rectangle({r.left() + left, r.top() + 2, 16, 11}, ink);
        painter.draw_string({r.left() + left + 3, r.top() + 4}, font::fixed_5x8, Color::black(), ink, tx_shown ? "TX" : "RX");
        left += 20;
    }
    const int width = std::max(0, end - left - 6);
    if (title.parent_rect().left() != left || title.parent_rect().width() != width)
        title.set_parent_rect({left, 0, width, 16});
}

void SystemStatusView::on_converter() {
    pmem::set_config_converter(!pmem::config_converter());

    // Poke to update tuning
    // NOTE: Code assumes here that a TX app isn't active, since RX & TX have diff tuning offsets
    // (and there's only one tuner in the radio so can't update tuner for both).
    // TODO: Maybe expose the 'enabled_' flag on models.
    receiver_model.set_target_frequency(receiver_model.target_frequency());
    refresh();
}

void SystemStatusView::on_bias_tee() {
    if (!portapack::get_antenna_bias()) {
        nav_.display_modal(
            "Bias voltage",
            "Enable DC voltage on\nantenna connector?",
            YESNO,
            [this](bool v) {
                if (v) {
                    portapack::set_antenna_bias(true);
                    receiver_model.set_antenna_bias();
                    transmitter_model.set_antenna_bias();
                    refresh();
                }
            });
    } else {
        portapack::set_antenna_bias(false);
        receiver_model.set_antenna_bias();
        transmitter_model.set_antenna_bias();

        // Ensure this is disabled. The models don't actually
        // update the radio unless they are 'enabled_'.
        radio::set_antenna_bias(false);
        refresh();
    }
}

void SystemStatusView::on_camera() {
    ensure_directory(screenshots_dir);
    auto path = next_filename_matching_pattern(screenshots_dir / u"SCR_????.PNG");

    if (path.empty())
        return;

    PNGWriter png;
    auto error = png.create(path);
    if (error)
        return;
    std::vector<ColorRGB888> row(ui::screen_width);
    for (int i = 0; i < screen_height; i++) {
        portapack::display.read_pixels({0, i, screen_width, 1}, row);
        png.write_scanline(row);
    }
}

void SystemStatusView::on_clk() {
    pmem::set_clkout_enabled(!pmem::clkout_enabled());
    portapack::clock_manager.enable_clock_output(pmem::clkout_enabled());
    refresh();
}

void SystemStatusView::on_sd_card() {
    if (!nav_.is_valid()) return;
    if (sd_info_up) return;
    sd_info_up = true;
    nav_.push<SetSDCardView>();
    nav_.set_on_pop([this]() {
        sd_info_up = false;
    });
}

void SystemStatusView::on_title() {
    if (nav_.is_top())
        nav_.push<AboutView>();
    else
        nav_.pop();
}

void SystemStatusView::rtc_battery_workaround() {
    if (sd_card::status() != sd_card::Status::Mounted)
        return;

    uint16_t year;
    uint8_t month;
    uint8_t day;
    FATTimestamp timestamp;
    rtc::RTC datetime;

    rtcGetTime(&RTCD1, &datetime);

    // if year is 0000, assume RTC battery is dead
    if (datetime.year() == 0) {
        // if timestamp file is present, use it's date and add 1 day
        if (std::filesystem::file_exists(DATE_FILEFLAG)) {
            timestamp = file_created_date(DATE_FILEFLAG);

            year = (timestamp.FAT_date >> 9) + 1980;
            month = (timestamp.FAT_date >> 5) & 0xF;
            day = timestamp.FAT_date & 0x1F;

            // bump to next month
            if (++day > rtc_time::days_per_month(year, month)) {
                day = 1;
                if (++month > 12) {
                    month = 1;
                    ++year;
                }
            }
        } else {
            ensure_directory(settings_dir);
            make_new_file(DATE_FILEFLAG);

            year = 1980;
            month = 1;
            day = 1;
        }

        // update RTC (keeps ticking while powered on regardless of RTC battery condition)
        rtc::RTC new_datetime{year, month, day, datetime.hour(), datetime.minute(), datetime.second()};
        rtcSetTime(&RTCD1, &new_datetime);

        // update file date
        timestamp.FAT_date = ((year - 1980) << 9) | ((uint16_t)month << 5) | day;
        timestamp.FAT_time = 0;
        file_update_date(DATE_FILEFLAG, timestamp);
    }
}

/* Information View *****************************************************/

InformationView::InformationView(
    NavigationView& nav)
    : nav_(nav) {
    add_children({&search_icon,
                  &search_label,
                  &ltime,
                  &info_rule});
    info_rule.set_parent_rect({0, 0, screen_width, 1});

    // InformationView exists once (SystemView member), so the file-scope
    // search label tone belongs to it.
#if GCC_VERSION_MISMATCH
    search_label.set("GCC WARN");
    search_tone = SurfaceText::Alert;
#endif

    if (firmware_checksum_error()) {
        search_label.set("FLASH ERR");
        search_tone = SurfaceText::Alert;
    }

    if (search_tone == SurfaceText::Alert) {
        search_icon.hidden(true);
        search_label.set_parent_rect({4, 0, 9 * 8, 16});
    }
    // paint() re-applies these so they follow theme changes.
    search_label.set_style(Theme::surface_style(search_tone));
    ltime.set_style(Theme::surface_style(SurfaceText::Text));
    refresh();
    set_dirty();
}

void InformationView::paint(Painter& painter) {
    const auto& chrome = Theme::chrome();

    // All children are repainted right after this, so their colours are taken
    // from the current theme here.
    set_colors(search_icon, chrome.accent, chrome.surface);
    search_label.set_style(Theme::surface_style(search_tone));
    ltime.set_style(Theme::surface_style(SurfaceText::Text));

    const Rect r = screen_rect();
    if (info_rule.parent_rect().width() != r.width())
        info_rule.set_parent_rect({0, 0, r.width(), 1});

    // The top row belongs to info_rule.
    painter.fill_rectangle({r.left(), r.top() + 1, r.width(), r.height() - 1}, chrome.surface);
    if (!pmem::hide_clock())
        painter.draw_vline({r.left() + 78, r.top() + 4}, 9, chrome.border);
}

void InformationView::refresh() {
    ltime.set_hide_clock(pmem::hide_clock());
    ltime.set_seconds_enabled(true);
    ltime.set_date_enabled(pmem::clock_with_date());
}

bool InformationView::firmware_checksum_error() {
    static bool fw_checksum_checked{false};
    static bool fw_checksum_error{false};

    // only checking firmware checksum once per boot
    if (!fw_checksum_checked) {
        fw_checksum_checked = true;
#ifdef PRALINE
        fw_checksum_error = (simple_checksum(FLASH_STARTING_ADDRESS, 4 * 1024 * 1024) != FLASH_EXPECTED_CHECKSUM);
        // TODO: This is a minimal workaround to fix the FLASH ERR checksum, bc GSG's cmake doesn't define the PortaRF board,
        // so if we do, we need to patch many codes. so we can't define the PortaRF board currently in our cmake.
        // discuss needed to find a better way but currently we need CI works and make hackrf pro works as much as possible.
#else
        fw_checksum_error = (simple_checksum(FLASH_STARTING_ADDRESS, FLASH_SIZE_LIMIT_MB * 1024 * 1024) != FLASH_EXPECTED_CHECKSUM);
#endif
    }
    return fw_checksum_error;
}

bool InformationView::on_touch(const TouchEvent event) {
    // The whole info bar is one touch target. Capture on Start so the End
    // event is delivered here, then act on release like a normal button tap.
    switch (event.type) {
        case TouchEvent::Type::End:
            if (nav_.is_valid())
                nav_.start_app_search();
            return true;
        default:
            return true;
    }
}

/* Navigation ************************************************************/

bool NavigationView::is_top() const {
    return view_stack.size() == 1;
}

bool NavigationView::is_valid() const {
    return view_stack.size() != 0;  // work around to check if nav is valid, not elegant i know. so TODO
}

View* NavigationView::push_view(std::unique_ptr<View> new_view) {
    free_view();
    const auto p = new_view.get();
    view_stack.emplace_back(ViewState{std::move(new_view), {}});

    update_view();
    return p;
}

void NavigationView::pop(bool trigger_update) {
    // Don't pop off the NavView.
    if (view_stack.size() <= 1)
        return;

    auto on_pop = view_stack.back().on_pop;

    free_view();
    view_stack.pop_back();

    // NB: These are executed _after_ the view has been
    // destroyed. The old view MUST NOT be referenced in
    // these callbacks or it will cause crashes.
    if (trigger_update) update_view();
    if (on_pop) on_pop();
}

void NavigationView::home(bool trigger_update) {
    while (view_stack.size() > 1) {
        pop(false);
    }

    m4_set_bundled_reloader(nullptr);
    if (trigger_update) update_view();
}

void NavigationView::display_modal(
    const std::string& title,
    const std::string& message) {
    display_modal(title, message, INFO, nullptr);
}

void NavigationView::display_modal(
    const std::string& title,
    const std::string& message,
    modal_t type,
    std::function<void(bool)> on_choice,
    bool compact) {
    push<ModalMessageView>(title, message, type, on_choice, compact);
}

void NavigationView::free_view() {
    // The focus_manager holds a raw pointer to the currently focused Widget.
    // It then tries to call blur() on that instance when the focus is changed.
    // This causes crashes if focused_widget has been deleted (as is the case
    // when a view is popped). Calling blur() here resets the focus_manager's
    // focus_widget pointer so focus can be called safely.
    this->blur();
    remove_child(view());
}

void NavigationView::update_view() {
    const auto& top = view_stack.back();
    auto top_view = top.view.get();

    add_child(top_view);
    auto newSize = (is_top()) ? Size{size().width(), size().height() - 16} : size();  // if top(), then there is the info bar at the bottom, so leave space for it
    top_view->set_parent_rect({{0, 0}, newSize});
    focus();
    // focus() may have opened a modal or popped the view.
    if (view() != top_view) return;
    set_dirty();

    if (on_view_changed)
        on_view_changed(*top_view);
}

Widget* NavigationView::view() const {
    return children_.empty() ? nullptr : children_[0];
}

void NavigationView::paint(Painter& painter) {
    // Children paint immediately after this call. A menu or dialog covers
    // its entire rect, even when the parent was invalidated by an overlay.
    auto* child = view();
    if (child && child->opaque() && !child->hidden()) {
        painter.fill_rectangle_except(screen_rect(), child->screen_rect(), style().background);
    } else {
        View::paint(painter);
    }
}

void NavigationView::focus() {
    if (view())
        view()->focus();
}

bool NavigationView::set_on_pop(std::function<void()> on_pop) {
    if (view_stack.size() <= 1)
        return false;

    auto& top = view_stack.back();
    if (top.on_pop)
        return false;

    top.on_pop = on_pop;
    return true;
}

void NavigationView::handle_autostart() {
    std::string autostart_app{""};
    SettingsStore nav_setting{
        "nav"sv,
        {{"autostart_app"sv, &autostart_app}}};
    if (!autostart_app.empty()) {
        bool started = false;
        // inner app
        if (StartAppByName(autostart_app.c_str())) {
            started = true;
        }

        if (!started) {
            // ppma

            if (ui::ExternalItemsMenuLoader::run_external_app(*this, autostart_app)) {
                started = true;
            }

            if (!started) {
                // ppmp / standalone
                std::string appwithpath = "/" + apps_dir.string() + "/" + autostart_app + ".ppmp";
                std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t> conv;
                std::filesystem::path pth = conv.from_bytes(appwithpath.c_str());
                if (ui::ExternalItemsMenuLoader::run_standalone_app(*this, pth)) {
                    started = true;
                }
            }
        }
        if (!started) {
            display_modal(
                "Notice", "Autostart failed:\n" +
                              autostart_app +
                              "\nupdate sdcard content\n" +
                              "and check if .ppma exists");
        }
    }  // autostart end
    return;
}

/* Helpers  **************************************************************/

static void add_app(NavigationView& nav, BtnGridView& grid, const AppInfo& app) {
    grid.add_item({app.displayName, app_icon_color(app.iconColor), app.icon,
                   [&nav, &app]() {
                       i2cdev::I2CDevManager::set_autoscan_interval(0);
                       m4_set_bundled_reloader(nullptr);
                       nav.push_view(app.viewFactory->produce(nav));
                   },
                   app.hint ? app.hint : app_mode(app.menuLocation, app.displayName)});
}

void add_external_items(NavigationView& nav, AppCategory category, BtnGridView& grid, size_t first_app) {
    auto external = ExternalItemsMenuLoader::load_external_items(category, nav);
    const bool legacy_order = category == AppCategory::Settings || category == AppCategory::Games || category == AppCategory::Utilities;
    if (legacy_order) {
        std::sort(external.begin(), external.end(), [](const auto& a, const auto& b) {
            return a.desired_position < b.desired_position;
        });
    }
    for (auto& item : external) {
        // A position in a former RX/TX menu has no meaning in a mixed list.
        if (legacy_order && item.desired_position >= 0)
            grid.insert_item(std::move(item), std::max<size_t>(first_app, item.desired_position));
        else
            grid.add_item(std::move(item));
    }

    if (grid.item_count() == first_app) {
        grid.add_item({sd_card::status() == sd_card::Status::Mounted ? "No apps found" : "Insert SD card", Theme::chrome().alert, &bitmap_sd_card_error,
                       [&nav]() {
                           nav.display_modal("SD Apps", sd_card::status() == sd_card::Status::Mounted
                                                            ? "No visible apps here.\nCheck AppManager or copy\nthe matching APPS folder."
                                                            : "SD card not mounted.\nInsert the card to load\napps for this category.");
                       }});
    } else if (!legacy_order) {
        grid.sort_apps(first_app);
    }
}

static void hackrf_mode(NavigationView& nav) {
    nav.push<ModalMessageView>(
        "HackRF mode",
        " This mode enables HackRF\n functionality. To return,\n  press the reset button.\n\n  Switch to HackRF mode?",
        YESNO,
        [](bool choice) {
            if (choice) {
                i2cdev::I2cDev_MAX17055* dev = (i2cdev::I2cDev_MAX17055*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDEVMDL_MAX17055);
                if (dev) {
                    dev->sleep_config(false);  // don't enable sleep even if no i2c communication. so we won't lose any data. on reboot (like exit hackrf mode) we set it to true again.
                }
                EventDispatcher::request_stop();
            }
        });
}

void CategoryMenuView::on_populate() {
    if (pmem::show_gui_return_icon())
        add_item({"..", Theme::chrome().text, &bitmap_icon_previous, [this]() { nav_.pop(); }});
    const auto first_app = item_count();
    for (const auto& app : NavigationView::appList) {
        if (!app.is_folder() && app_category(app.menuLocation, app.displayName) == category_)
            add_app(nav_, *this, app);
    }
    if (category_ == AppCategory::Utilities) {
        add_item({"HackRF", Theme::chrome().accent, &bitmap_icon_hackrf, [this]() { hackrf_mode(nav_); }});
    }
    add_external_items(nav_, category_, *this, first_app);
}

/* AppSearchResultsView *************************************************/

AppSearchResultsView::AppSearchResultsView(NavigationView& nav, std::vector<AppSearchEntry>&& entries)
    : BtnGridView{nav}, entries_(std::move(entries)) {}

void AppSearchResultsView::on_populate() {
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& entry = entries_[i];
        // The lightweight search enumerator doesn't decode external bitmaps.
        add_item({entry.display,
                  entry.factory ? Color::green() : Color::orange(),
                  nullptr,
                  [this, i]() {
                      // Read the target off entries_ and pass it by value: the
                      // call below frees this view via home(), so nothing after
                      // it may touch 'this' or its members.
                      nav_.launch_search_entry(entries_[i].factory, entries_[i].call_name, entries_[i].standalone);
                  },
                  entry.mode});
    }
}

/* SystemMenuView ********************************************************/

SystemMenuView::SystemMenuView(NavigationView& nav)
    : BtnGridView{nav, Layout::Home} {}

void SystemMenuView::on_populate() {
    for (const auto& app : NavigationView::appList)
        if (app.is_folder()) add_app(nav_, *this, app);
}

bool SystemMenuView::on_keyboard(KeyboardEvent event) {
    if (event != '/') return BtnGridView::on_keyboard(event);
    nav_.start_app_search();
    return true;
}

/* SystemView ************************************************************/

SystemView::SystemView(
    Context& context,
    const Rect parent_rect)
    : View{parent_rect},
      context_(context) {
    set_style(Theme::getInstance()->bg_darkest);

    constexpr Dim status_view_height = 16;
    constexpr Dim info_view_height = 16;

    add_child(&status_view);
    status_view.set_parent_rect(
        {{0, 0},
         {parent_rect.width(), status_view_height}});
    status_view.on_back = [this]() {
        this->navigation_view.pop();
    };

    add_child(&navigation_view);
    navigation_view.set_parent_rect(
        {{0, status_view_height},
         {parent_rect.width(), static_cast<Dim>(parent_rect.height() - status_view_height)}});

    add_child(&info_view);
    info_view.set_parent_rect(
        {{0, screen_height - 16},
         {screen_width, info_view_height}});

    navigation_view.on_view_changed = [this](const View& new_view) {
        app_menu::can_prefetch = this->navigation_view.is_top();
        if (!this->navigation_view.is_top()) {
            remove_child(&info_view);
        } else {
            add_child(&info_view);
            info_view.refresh();
            i2cdev::I2CDevManager::set_autoscan_interval(3);  // turn on autoscan in sysmainv
        }

        this->status_view.set_back_enabled(!this->navigation_view.is_top());
        this->status_view.set_title_image_enabled(this->navigation_view.is_top());
        this->status_view.set_title(new_view.title());
        this->status_view.set_dirty();
        // The new view repaints over any notification entries below the title
        // bar; they paint after it (child order), so redraw them on top.
        dirty_children(this->notification_view);
    };

    navigation_view.push<SystemMenuView>();

    add_child(&notification_view);

    if (pmem::config_splash()) {
        navigation_view.push<SplashScreenView>();
        app_menu::can_prefetch = true;
    }
    status_view.set_back_enabled(false);
    status_view.set_title_image_enabled(true);
    status_view.set_dirty();
}

Context& SystemView::context() const {
    return context_;
}
NavigationView* SystemView::get_navigation_view() {
    return &navigation_view;
}
SystemStatusView* SystemView::get_status_view() {
    return &status_view;
}

void SystemView::toggle_overlay() {
    static uint8_t last_perf_counter_status = shared_memory.request_m4_performance_counter;
    switch (++overlay_active) {
        case 1:
            overlay = std::make_unique<DfuMenu>(navigation_view);
            this->add_child(overlay.get());
            this->set_dirty();
            shared_memory.request_m4_performance_counter = 1;
            shared_memory.m4_performance_counter = 0;
            shared_memory.m4_heap_usage = 0;
            shared_memory.m4_stack_usage = 0;
            break;
        case 2:
            this->remove_child(overlay.get());
            overlay.reset();
            overlay2 = std::make_unique<DfuMenu2>(navigation_view);
            this->add_child(overlay2.get());
            this->set_dirty();
            shared_memory.request_m4_performance_counter = 2;
            break;
        case 3:
            this->remove_child(overlay2.get());
            overlay2.reset();
            this->set_dirty();
            shared_memory.request_m4_performance_counter = last_perf_counter_status;
            overlay_active = 0;
    }
}

void SystemView::paint_overlay() {
    // Runs on every LCD frame sync, right before the widget tree is painted.
    const bool tx = transmitter_model.is_enabled();
    const bool rx = !tx && receiver_model.is_enabled();
    if (tx != tx_shown || rx != rx_shown) {
        tx_shown = tx;
        rx_shown = rx;
        status_view.set_dirty();
    }

    // Never write a menu highlight through a notification or a debug overlay.
    // Dismissing either layer already repaints the entire underlying view.
    if (!overlay_active && notification_view.children().empty()) {
        Painter painter;
        BtnGridView::animate_focus(painter);
    }

    // A bar child repaints its full cell, rule row included, so redraw the
    // rule after it in the same pass.
    if (ui::is_dirty()) {
        if (!status_view.hidden()) {
            if (covered_by(notification_view, status_view.screen_rect())) {
                // A notification hides the whole title bar: drop the bar's
                // pending repaints (clock, battery, SD, title...) so nothing is
                // drawn under it and it never has to be repainted on top. Closing
                // a notification dirties the whole SystemView (see
                // NotificationView::rearrange_notifications()), which repaints
                // the bar from its current state.
                clean_tree(status_view);
            } else if (children_dirty(status_view, title_rule)) {
                title_rule.set_dirty();
            }
        }
        if (info_view.parent() != nullptr && children_dirty(info_view, info_rule))
            info_rule.set_dirty();
    }

    // Static variable to store the timestamp of the last update
    static systime_t last_update_time = 0;

    if (overlay_active) {
        // Update exactly once per second (CH_FREQUENCY equals 1 second of ticks)
        // This replaces the old hardcoded bit-shift logic for better portability
        if ((chTimeNow() - last_update_time) < CH_FREQUENCY)
            return;

        // One second has passed, save the new timestamp
        last_update_time = chTimeNow();

        if (overlay_active == 1 && overlay)
            overlay->set_dirty();
        else if (overlay_active == 2 && overlay2)
            overlay2->set_dirty();
    }
}

void SystemView::set_app_fullscreen(bool fullscreen) {
    auto parent_rect = screen_rect();
    Dim status_view_height = (fullscreen) ? 0 : 16;
    status_view.hidden(fullscreen);
    navigation_view.set_parent_rect(
        {{0, status_view_height},
         {parent_rect.width(), static_cast<Dim>(parent_rect.height() - status_view_height)}});
    // Resizing repaints the navigation area over any notification entries.
    dirty_children(notification_view);
}

/* ***********************************************************************/

void SplashScreenView::focus() {
    button_done.focus();
}

SplashScreenView::SplashScreenView(NavigationView& nav)
    : nav_(nav) {
    add_children({
        &button_done,
        // &bmp_view
    });
    button_done.on_select = [this](Button&) {
        handle_pop();
    };
}

void SplashScreenView::get_random_splash_file(std::filesystem::path& path) {
    path = u"";

    srand(LPC_RTC->CTIME0);

    DIR dir;
    FILINFO fno;
    int32_t valid_count = 0;

    // Open directory
    if (f_opendir(&dir, (const TCHAR*)splash_dir.c_str()) == FR_OK) {
        while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != 0) {
            // Skip directories
            if (fno.fattrib & AM_DIR) continue;
            int len = 0;
            while (fno.fname[len]) len++;  // Get length
            if (len >= 4) {
                const TCHAR* ext = &fno.fname[len - 4];
                // Check extension case-insensitively
                if (ext[0] == '.' &&
                    (ext[1] == 'B' || ext[1] == 'b') &&
                    (ext[2] == 'M' || ext[2] == 'm') &&
                    (ext[3] == 'P' || ext[3] == 'p')) {
                    valid_count++;
                    // Reservoir Sampling:
                    if ((rand() % valid_count) == 0) {
                        path = splash_dir / fno.fname;
                    }
                }
            }
        }
        f_closedir(&dir);
    }
}

void SplashScreenView::paint(Painter& painter) {
    set_clean();
    // if (!bmp_view.load_bmp(splash_dot_bmp)) { //--too slow drawing, bc of the more bmp format support, and up-> down drawing
    if (portapack::display.draw_bmp_from_sdcard_file({0, 0}, splash_dot_bmp)) return;
    // ^ try draw bmp file from sdcard at (0,0), and the (0,0) already bypassed the status bar, so actual pos is (0, STATUS_BAR_HEIGHT)

    std::filesystem::path path{};
    get_random_splash_file(path);
    if (portapack::display.draw_bmp_from_sdcard_file({0, 0}, path)) return;

    // No BMP available: draw the built-in boot screen in its finished state,
    // inside this view so the title bar above stays intact.
    const Rect area = screen_rect();
    nx_splash::draw_background(painter, area);
    nx_splash::draw_progress(painter, 100, area);
}

bool SplashScreenView::on_touch(const TouchEvent event) {
    /* the event thing were resolved by HTotoo, talked here https://discord.com/channels/719669764804444213/956561375155589192/1287756910950486027
     * the touch screen policy can be better, talked here https://discord.com/channels/719669764804444213/956561375155589192/1198926225897443328
     * this workaround discussed here: https://discord.com/channels/719669764804444213/1170738202924044338/1295630640158478418
     */

    if (!nav_.is_valid()) {
        return false;
    }

    switch (event.type) {
        case TouchEvent::Type::Start:
            handle_pop();
            return false;
        default:
            break;
    }

    return false;
}

void SplashScreenView::handle_pop() {
    if (nav_.is_valid()) {
        nav_.pop();
    }
}

/* NotImplementedView ****************************************************/

/*NotImplementedView::NotImplementedView(NavigationView& nav) {
        button_done.on_select = [&nav](Button&){
                nav.pop();
        };

        add_children({
                &text_title,
                &button_done,
        });
}

void NotImplementedView::focus() {
        button_done.focus();
}*/

/* ModalMessageView ******************************************************/

ModalMessageView::ModalMessageView(
    NavigationView& nav,
    const std::string& title,
    const std::string& message,
    modal_t type,
    std::function<void(bool)> on_choice,
    bool compact)
    : title_{title},
      message_{message},
      type_{type},
      on_choice_{on_choice},
      compact{compact} {
    set_opaque();
    if (type == INFO) {
        add_child(&button_ok);
        button_ok.on_select = [this, &nav](Button&) {
            if (on_choice_) on_choice_(true);
            nav.pop();
        };

    } else if (type == YESNO) {
        add_children({&button_yes,
                      &button_no});

        button_yes.on_select = [this, &nav](Button&) {
            if (on_choice_) on_choice_(true);
            nav.pop();
        };
        button_no.on_select = [this, &nav](Button&) {
            if (on_choice_) on_choice_(false);
            nav.pop();
        };

    } else {  // ABORT
        add_child(&button_ok);

        button_ok.on_select = [this, &nav](Button&) {
            // The first pop destroys this button and its lambda captures.
            auto& navigation = nav;
            if (on_choice_) on_choice_(true);
            navigation.pop(false);
            navigation.pop();
        };
    }
}

// Consume one line, respecting explicit breaks and splitting long filenames
// only when a word cannot fit. Both measuring and painting use the same walk.
static std::string_view next_message_line(std::string_view& rest, size_t columns) {
    const auto end = rest.find('\n');
    size_t length = std::min(end, rest.size());
    size_t skip = end != std::string_view::npos;
    if (length > columns) {
        const auto space = rest.rfind(' ', columns);
        skip = space != std::string_view::npos && space != 0;
        length = skip ? space : columns;
    }
    const auto line = rest.substr(0, length);
    rest.remove_prefix(length + skip);
    return line;
}

void ModalMessageView::paint(Painter& painter) {
    const auto& c = Theme::chrome();
    const bool error = type_ == ABORT || contains_nocase(title_, "error") || contains_nocase(title_, "fail");
    const bool choice = type_ == YESNO;
    const Color accent = error ? c.alert : c.accent;
    const Rect r = screen_rect();
    const int margin = UI_POS_WIDTH(1);
    const size_t columns = std::max(1, (r.width() - 2 * margin) / UI_POS_DEFAULT_WIDTH);
    const int step = UI_POS_DEFAULT_HEIGHT;
    const int button_h = compact ? 32 : 40;
    const int header_h = compact ? 0 : 32;
    const int controls_h = button_h + 16;
    const int max_lines = (r.height() - header_h - controls_h - 8) / step;
    std::string_view rest{message_};
    int lines = 0;
    while (!rest.empty() && lines < max_lines) {
        next_message_line(rest, columns);
        ++lines;
    }

    // Short prompts stay near their actions. Long messages grow towards the
    // edges, reclaiming padding before they lose any text rows.
    const int body_h = std::max(compact ? 0 : 80, lines * step + (compact ? 12 : 32));
    const int height = std::min<int>(r.height(), header_h + body_h + controls_h);
    const Rect panel{r.left() + 2, r.top() + (r.height() - height) / 2, r.width() - 4, height};
    painter.fill_rectangle_except(r, panel, c.canvas);

    Rect holes[30];  // 480px display: at most 26 lines, plus heading and buttons.
    size_t n = 0;
    const int button_y = panel.bottom() - button_h - 8;
    const int button_w = choice ? (r.width() - 2 * margin - 8) / 2 : UI_POS_WIDTH(12);
    for (auto child : children()) {
        if (child->hidden()) continue;
        const int x = !choice ? (r.width() - button_w) / 2 : child == &button_yes ? margin
                                                                                  : r.width() - margin - button_w;
        child->set_parent_rect({x, button_y - r.top(), button_w, button_h});
        holes[n++] = child->screen_rect();
    }

    const int left = r.left() + margin;
    if (!compact) {
        const auto& icon = error ? bitmap_icon_warning : choice ? bitmap_icon_confirm
                                                                : bitmap_icon_notice;
        const int y = panel.top() + 8;
        painter.draw_bitmap({left, y}, icon, accent, c.surface);
        holes[n++] = {left, y, 16, 16};
        const int x = left + 22;
        const int right = r.right() - margin;
        const auto title = std::string_view{title_}.substr(0, (right - x) / 8);
        const int w = painter.draw_string({x, y}, font::fixed_8x16, c.text, c.surface, title);
        holes[n++] = {x, y, w, step};
        const std::string_view tag = error ? "ERROR" : choice ? "CONFIRM"
                                                              : "NOTICE";
        const int tag_x = right - static_cast<int>(tag.size()) * 5;
        if (x + w + 8 <= tag_x) {
            painter.draw_string({tag_x, y + 4}, font::fixed_5x8, accent, c.surface, tag);
            holes[n++] = {tag_x, y + 4, right - tag_x, 8};
        }
    }

    rest = message_;
    const int text_top = panel.top() + header_h + (height - controls_h - header_h - lines * step) / 2;
    for (int i = 0; i < lines && n < std::size(holes); ++i) {
        const auto line = next_message_line(rest, columns);
        if (line.empty()) continue;
        const int x = !compact && lines <= 2 ? r.center().x() - static_cast<int>(line.size()) * 4 : left;
        const int y = text_top + i * step;
        const int w = painter.draw_string({x, y}, font::fixed_8x16, c.text, c.surface, line);
        holes[n++] = {x, y, w, step};
    }

    paint_nx_panel(painter, panel, error ? c.alert : c.border, holes, n);
    if (!compact) {
        const int y = panel.top() + header_h - 1;
        painter.draw_hline({left, y}, 16, accent);
        painter.draw_hline({left + 16, y}, r.width() - 2 * margin - 16, c.border_muted);
    }
}

void ModalMessageView::focus() {
    if ((type_ == YESNO)) {
        button_yes.focus();
    } else {
        button_ok.focus();
    }
}

} /* namespace ui */
