#include "theme.hpp"

namespace ui {

namespace {

constexpr ThemeChrome chrome_default{
    .canvas = {0, 0, 0},
    .surface = {31, 31, 31},
    .elevated = {63, 63, 63},
    .accent = {255, 255, 0},
    .accent_bright = {255, 255, 153},
    .border = {127, 127, 127},
    .border_muted = {48, 48, 48},
    .ok = {0, 255, 0},
    .alert = {255, 0, 0},
    .text = {255, 255, 255},
    .text_dim = {191, 191, 191},
    .text_off = {96, 96, 96},
};

constexpr ThemeChrome chrome_yellow{
    .canvas = {31, 31, 0},
    .surface = {64, 64, 0},
    .elevated = {102, 102, 0},
    .accent = {255, 255, 0},
    .accent_bright = {255, 255, 204},
    .border = {153, 153, 0},
    .border_muted = {76, 76, 0},
    .ok = {0, 255, 0},
    .alert = {255, 0, 0},
    .text = {255, 255, 255},
    .text_dim = {191, 191, 191},
    .text_off = {128, 128, 0},
};

constexpr ThemeChrome chrome_aqua{
    .canvas = {0, 31, 31},
    .surface = {0, 64, 64},
    .elevated = {0, 102, 102},
    .accent = {0, 255, 255},
    .accent_bright = {204, 255, 255},
    .border = {0, 153, 153},
    .border_muted = {0, 76, 76},
    .ok = {0, 255, 0},
    .alert = {255, 0, 0},
    .text = {255, 255, 255},
    .text_dim = {191, 191, 191},
    .text_off = {0, 128, 128},
};

constexpr ThemeChrome chrome_green{
    .canvas = {0, 33, 4},
    .surface = {0, 56, 7},
    .elevated = {0, 79, 9},
    .accent = {255, 175, 0},
    .accent_bright = {255, 255, 0},
    .border = {0, 143, 17},
    .border_muted = {0, 64, 8},
    .ok = {0, 255, 0},
    .alert = {255, 0, 0},
    .text = {255, 255, 255},
    .text_dim = {191, 191, 191},
    .text_off = {0, 99, 12},
};

constexpr ThemeChrome chrome_red{
    .canvas = {33, 4, 0},
    .surface = {56, 7, 0},
    .elevated = {79, 9, 0},
    .accent = {255, 175, 0},
    .accent_bright = {255, 255, 0},
    .border = {143, 17, 0},
    .border_muted = {64, 8, 0},
    .ok = {0, 255, 0},
    .alert = {255, 80, 80},
    .text = {255, 255, 255},
    .text_dim = {191, 191, 191},
    .text_off = {99, 12, 0},
};

constexpr ThemeChrome chrome_dark{
    .canvas = {0, 0, 0},
    .surface = {16, 16, 16},
    .elevated = {48, 48, 48},
    .accent = {192, 192, 192},
    .accent_bright = {255, 255, 255},
    .border = {64, 64, 64},
    .border_muted = {32, 32, 32},
    .ok = {0, 255, 0},
    .alert = {255, 0, 0},
    .text = {255, 255, 255},
    .text_dim = {128, 128, 128},
    .text_off = {96, 96, 96},
};

// Nextorix dark palette, quantised to the LCD's RGB565 by Color.
constexpr ThemeChrome chrome_amber{
    .canvas = Color::RGB(0x151619),
    .surface = Color::RGB(0x1e1f23),
    .elevated = Color::RGB(0x28292e),
    .accent = Color::RGB(0xff7f00),
    .accent_bright = Color::RGB(0xffa04b),
    .border = Color::RGB(0x48494f),
    .border_muted = Color::RGB(0x37383c),
    .ok = Color::RGB(0x57d6a2),
    .alert = Color::RGB(0xff6159),
    .text = Color::RGB(0xf8f7f4),
    .text_dim = Color::RGB(0xb6b7bc),
    .text_off = Color::RGB(0x75767e),
};

constexpr size_t style_count = 24;
constexpr size_t surface_style_count = 5;

using StyleField = Style* ThemeTemplate::*;

// Same order as the Style* fields of ThemeTemplate and the entries of each theme_styles row.
const StyleField style_fields[style_count] = {
    &ThemeTemplate::bg_lightest,
    &ThemeTemplate::bg_lightest_small,
    &ThemeTemplate::bg_light,
    &ThemeTemplate::bg_medium,
    &ThemeTemplate::bg_dark,
    &ThemeTemplate::bg_darker,
    &ThemeTemplate::bg_darkest,
    &ThemeTemplate::bg_darkest_small,
    &ThemeTemplate::bg_important_small,
    &ThemeTemplate::error_dark,
    &ThemeTemplate::warning_dark,
    &ThemeTemplate::ok_dark,
    &ThemeTemplate::fg_dark,
    &ThemeTemplate::fg_medium,
    &ThemeTemplate::fg_light,
    &ThemeTemplate::fg_red,
    &ThemeTemplate::fg_green,
    &ThemeTemplate::fg_yellow,
    &ThemeTemplate::fg_orange,
    &ThemeTemplate::fg_blue,
    &ThemeTemplate::fg_cyan,
    &ThemeTemplate::fg_darkcyan,
    &ThemeTemplate::fg_magenta,
    &ThemeTemplate::option_active,
};

const ThemeChrome* const theme_chromes[Theme::MAX] = {
    &chrome_default,
    &chrome_yellow,
    &chrome_aqua,
    &chrome_green,
    &chrome_red,
    &chrome_dark,
    &chrome_amber,
};

// Style has only const members, so nothing can write through the non-const
// pointers ThemeTemplate stores; these tables stay in flash.
const Style theme_styles[Theme::MAX][style_count] = {
    {
        // DefaultGrey
        {font::fixed_8x16, Color::white(), Color::black()},        // bg_lightest
        {font::fixed_5x8, Color::white(), Color::black()},         // bg_lightest_small
        {font::fixed_8x16, Color::light_grey(), Color::white()},   // bg_light
        {font::fixed_8x16, Color::grey(), Color::white()},         // bg_medium
        {font::fixed_8x16, Color::dark_grey(), Color::white()},    // bg_dark
        {font::fixed_8x16, Color::darker_grey(), Color::white()},  // bg_darker
        {font::fixed_8x16, Color::black(), Color::white()},        // bg_darkest
        {font::fixed_5x8, Color::black(), Color::white()},         // bg_darkest_small
        {font::fixed_5x8, Color::yellow(), Color::black()},        // bg_important_small
        {font::fixed_8x16, Color::black(), Color::red()},          // error_dark
        {font::fixed_8x16, Color::black(), Color::yellow()},       // warning_dark
        {font::fixed_8x16, Color::black(), Color::green()},        // ok_dark
        {font::fixed_8x16, Color::black(), Color::dark_grey()},    // fg_dark
        {font::fixed_8x16, Color::black(), Color::grey()},         // fg_medium
        {font::fixed_8x16, Color::black(), Color::light_grey()},   // fg_light
        {font::fixed_8x16, Color::black(), Color::red()},          // fg_red
        {font::fixed_8x16, Color::black(), Color::green()},        // fg_green
        {font::fixed_8x16, Color::black(), Color::yellow()},       // fg_yellow
        {font::fixed_8x16, Color::black(), Color::orange()},       // fg_orange
        {font::fixed_8x16, Color::black(), Color::blue()},         // fg_blue
        {font::fixed_8x16, Color::black(), Color::cyan()},         // fg_cyan
        {font::fixed_8x16, Color::black(), Color::dark_cyan()},    // fg_darkcyan
        {font::fixed_8x16, Color::black(), Color::magenta()},      // fg_magenta
        {font::fixed_8x16, Color::blue(), Color::white()},         // option_active
    },
    {
        // Yellow
        {font::fixed_8x16, {255, 255, 204}, Color::black()},   // bg_lightest
        {font::fixed_5x8, {255, 255, 204}, Color::black()},    // bg_lightest_small
        {font::fixed_8x16, {255, 255, 102}, Color::white()},   // bg_light
        {font::fixed_8x16, {204, 204, 0}, Color::white()},     // bg_medium
        {font::fixed_8x16, {153, 153, 0}, Color::white()},     // bg_dark
        {font::fixed_8x16, {102, 102, 0}, Color::white()},     // bg_darker
        {font::fixed_8x16, {31, 31, 0}, Color::white()},       // bg_darkest
        {font::fixed_5x8, {31, 31, 0}, Color::white()},        // bg_darkest_small
        {font::fixed_5x8, Color::yellow(), {31, 31, 0}},       // bg_important_small
        {font::fixed_8x16, {31, 31, 0}, Color::red()},         // error_dark
        {font::fixed_8x16, {31, 31, 0}, Color::yellow()},      // warning_dark
        {font::fixed_8x16, {31, 31, 0}, Color::green()},       // ok_dark
        {font::fixed_8x16, {31, 31, 0}, {153, 153, 0}},        // fg_dark
        {font::fixed_8x16, {31, 31, 0}, {204, 204, 0}},        // fg_medium
        {font::fixed_8x16, {31, 31, 0}, Color::light_grey()},  // fg_light
        {font::fixed_8x16, {31, 31, 0}, Color::red()},         // fg_red
        {font::fixed_8x16, {31, 31, 0}, Color::green()},       // fg_green
        {font::fixed_8x16, {31, 31, 0}, Color::yellow()},      // fg_yellow
        {font::fixed_8x16, {31, 31, 0}, Color::orange()},      // fg_orange
        {font::fixed_8x16, {31, 31, 0}, Color::blue()},        // fg_blue
        {font::fixed_8x16, {31, 31, 0}, Color::cyan()},        // fg_cyan
        {font::fixed_8x16, {31, 31, 0}, Color::dark_cyan()},   // fg_darkcyan
        {font::fixed_8x16, {31, 31, 0}, Color::magenta()},     // fg_magenta
        {font::fixed_8x16, Color::orange(), Color::white()},   // option_active
    },
    {
        // Aqua
        {font::fixed_8x16, {204, 255, 255}, Color::black()},   // bg_lightest
        {font::fixed_5x8, {204, 255, 255}, Color::black()},    // bg_lightest_small
        {font::fixed_8x16, {102, 255, 255}, Color::white()},   // bg_light
        {font::fixed_8x16, {0, 144, 200}, Color::white()},     // bg_medium
        {font::fixed_8x16, {0, 153, 153}, Color::white()},     // bg_dark
        {font::fixed_8x16, {0, 102, 102}, Color::white()},     // bg_darker
        {font::fixed_8x16, {0, 31, 31}, Color::white()},       // bg_darkest
        {font::fixed_5x8, {0, 31, 31}, Color::white()},        // bg_darkest_small
        {font::fixed_5x8, Color::yellow(), {0, 31, 31}},       // bg_important_small
        {font::fixed_8x16, {0, 31, 31}, Color::red()},         // error_dark
        {font::fixed_8x16, {0, 31, 31}, Color::yellow()},      // warning_dark
        {font::fixed_8x16, {0, 31, 31}, Color::green()},       // ok_dark
        {font::fixed_8x16, {0, 31, 31}, {0, 153, 153}},        // fg_dark
        {font::fixed_8x16, {0, 31, 31}, {0, 204, 204}},        // fg_medium
        {font::fixed_8x16, {0, 31, 31}, Color::light_grey()},  // fg_light
        {font::fixed_8x16, {0, 31, 31}, Color::red()},         // fg_red
        {font::fixed_8x16, {31, 31, 0}, Color::green()},       // fg_green
        {font::fixed_8x16, {0, 31, 31}, Color::yellow()},      // fg_yellow
        {font::fixed_8x16, {0, 31, 31}, Color::orange()},      // fg_orange
        {font::fixed_8x16, {0, 31, 31}, Color::blue()},        // fg_blue
        {font::fixed_8x16, {0, 31, 31}, Color::cyan()},        // fg_cyan
        {font::fixed_8x16, {0, 31, 31}, Color::dark_cyan()},   // fg_darkcyan
        {font::fixed_8x16, {0, 31, 31}, Color::magenta()},     // fg_magenta
        {font::fixed_8x16, Color::blue(), Color::white()},     // option_active
    },
    {
        // Green
        {font::fixed_8x16, {0, 245, 29}, Color::black()},     // bg_lightest
        {font::fixed_5x8, {0, 245, 29}, Color::black()},      // bg_lightest_small
        {font::fixed_8x16, {0, 212, 25}, Color::white()},     // bg_light
        {font::fixed_8x16, {0, 143, 17}, Color::white()},     // bg_medium
        {font::fixed_8x16, {0, 99, 12}, Color::white()},      // bg_dark
        {font::fixed_8x16, {0, 79, 9}, Color::white()},       // bg_darker
        {font::fixed_8x16, {0, 33, 4}, Color::white()},       // bg_darkest
        {font::fixed_5x8, {0, 33, 4}, Color::white()},        // bg_darkest_small
        {font::fixed_5x8, Color::yellow(), {0, 33, 4}},       // bg_important_small
        {font::fixed_8x16, {0, 33, 4}, Color::red()},         // error_dark
        {font::fixed_8x16, {0, 33, 4}, Color::yellow()},      // warning_dark
        {font::fixed_8x16, {0, 33, 4}, Color::green()},       // ok_dark
        {font::fixed_8x16, {0, 33, 4}, {0, 99, 12}},          // fg_dark
        {font::fixed_8x16, {0, 33, 4}, {0, 143, 17}},         // fg_medium
        {font::fixed_8x16, {0, 33, 4}, Color::light_grey()},  // fg_light
        {font::fixed_8x16, {0, 33, 4}, Color::red()},         // fg_red
        {font::fixed_8x16, {0, 33, 4}, Color::green()},       // fg_green
        {font::fixed_8x16, {0, 33, 4}, Color::yellow()},      // fg_yellow
        {font::fixed_8x16, {0, 33, 4}, Color::orange()},      // fg_orange
        {font::fixed_8x16, {0, 33, 4}, Color::blue()},        // fg_blue
        {font::fixed_8x16, {0, 33, 4}, Color::cyan()},        // fg_cyan
        {font::fixed_8x16, {0, 33, 4}, Color::dark_cyan()},   // fg_darkcyan
        {font::fixed_8x16, {0, 33, 4}, Color::magenta()},     // fg_magenta
        {font::fixed_8x16, Color::orange(), Color::white()},  // option_active
    },
    {
        // Red
        {font::fixed_8x16, {245, 29, 0}, Color::black()},     // bg_lightest
        {font::fixed_5x8, {245, 29, 0}, Color::black()},      // bg_lightest_small
        {font::fixed_8x16, {212, 25, 0}, Color::white()},     // bg_light
        {font::fixed_8x16, {143, 17, 0}, Color::white()},     // bg_medium
        {font::fixed_8x16, {99, 12, 0}, Color::white()},      // bg_dark
        {font::fixed_8x16, {79, 9, 0}, Color::white()},       // bg_darker
        {font::fixed_8x16, {33, 4, 0}, Color::white()},       // bg_darkest
        {font::fixed_5x8, {33, 4, 0}, Color::white()},        // bg_darkest_small
        {font::fixed_5x8, Color::yellow(), {33, 4, 0}},       // bg_important_small
        {font::fixed_8x16, {33, 4, 0}, Color::red()},         // error_dark
        {font::fixed_8x16, {33, 4, 0}, Color::yellow()},      // warning_dark
        {font::fixed_8x16, {33, 4, 0}, Color::green()},       // ok_dark
        {font::fixed_8x16, {33, 4, 0}, {99, 12, 0}},          // fg_dark
        {font::fixed_8x16, {33, 4, 0}, {143, 17, 0}},         // fg_medium
        {font::fixed_8x16, {33, 4, 0}, Color::light_grey()},  // fg_light
        {font::fixed_8x16, {33, 4, 0}, Color::red()},         // fg_red
        {font::fixed_8x16, {33, 4, 0}, Color::green()},       // fg_green
        {font::fixed_8x16, {33, 4, 0}, Color::yellow()},      // fg_yellow
        {font::fixed_8x16, {33, 4, 0}, Color::orange()},      // fg_orange
        {font::fixed_8x16, {33, 4, 0}, Color::blue()},        // fg_blue
        {font::fixed_8x16, {33, 4, 0}, Color::cyan()},        // fg_cyan
        {font::fixed_8x16, {33, 4, 0}, Color::dark_cyan()},   // fg_darkcyan
        {font::fixed_8x16, {33, 4, 0}, Color::magenta()},     // fg_magenta
        {font::fixed_8x16, Color::orange(), Color::white()},  // option_active
    },
    {
        // Dark
        {font::fixed_8x16, {32, 32, 32}, Color::white()},        // bg_lightest
        {font::fixed_5x8, {32, 32, 32}, Color::white()},         // bg_lightest_small
        {font::fixed_8x16, {24, 24, 24}, Color::white()},        // bg_light
        {font::fixed_8x16, {16, 16, 16}, Color::white()},        // bg_medium
        {font::fixed_8x16, {8, 8, 8}, Color::white()},           // bg_dark
        {font::fixed_8x16, {4, 4, 4}, Color::white()},           // bg_darker
        {font::fixed_8x16, Color::black(), Color::white()},      // bg_darkest
        {font::fixed_5x8, Color::black(), Color::white()},       // bg_darkest_small
        {font::fixed_5x8, {64, 64, 64}, Color::white()},         // bg_important_small
        {font::fixed_8x16, Color::black(), Color::red()},        // error_dark
        {font::fixed_8x16, Color::black(), Color::yellow()},     // warning_dark
        {font::fixed_8x16, Color::black(), Color::green()},      // ok_dark
        {font::fixed_8x16, Color::black(), {96, 96, 96}},        // fg_dark
        {font::fixed_8x16, Color::black(), {128, 128, 128}},     // fg_medium
        {font::fixed_8x16, Color::black(), Color::white()},      // fg_light
        {font::fixed_8x16, Color::black(), Color::red()},        // fg_red
        {font::fixed_8x16, Color::black(), Color::green()},      // fg_green
        {font::fixed_8x16, Color::black(), Color::yellow()},     // fg_yellow
        {font::fixed_8x16, Color::black(), Color::orange()},     // fg_orange
        {font::fixed_8x16, Color::black(), Color::blue()},       // fg_blue
        {font::fixed_8x16, Color::black(), Color::cyan()},       // fg_cyan
        {font::fixed_8x16, Color::black(), Color::dark_cyan()},  // fg_darkcyan
        {font::fixed_8x16, Color::black(), Color::magenta()},    // fg_magenta
        {font::fixed_8x16, {64, 64, 64}, Color::white()},        // option_active
    },
    {
        // NextorixAmber
        {font::fixed_8x16, chrome_amber.accent, Color::black()},              // bg_lightest
        {font::fixed_5x8, chrome_amber.accent, Color::black()},               // bg_lightest_small
        {font::fixed_8x16, chrome_amber.border, chrome_amber.text},           // bg_light
        {font::fixed_8x16, chrome_amber.elevated, chrome_amber.text},         // bg_medium
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.text},          // bg_dark
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.text},          // bg_darker
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.text},           // bg_darkest
        {font::fixed_5x8, chrome_amber.canvas, chrome_amber.text},            // bg_darkest_small
        {font::fixed_5x8, chrome_amber.accent_bright, Color::black()},        // bg_important_small
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.alert},          // error_dark
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.accent_bright},  // warning_dark
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.ok},             // ok_dark
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.text_off},       // fg_dark
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.text_dim},       // fg_medium
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.text},           // fg_light
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.alert},          // fg_red
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.ok},             // fg_green
        {font::fixed_8x16, chrome_amber.canvas, {255, 213, 79}},              // fg_yellow
        {font::fixed_8x16, chrome_amber.canvas, chrome_amber.accent},         // fg_orange
        {font::fixed_8x16, chrome_amber.canvas, {77, 163, 255}},              // fg_blue
        {font::fixed_8x16, chrome_amber.canvas, {64, 200, 208}},              // fg_cyan
        {font::fixed_8x16, chrome_amber.canvas, {42, 138, 144}},              // fg_darkcyan
        {font::fixed_8x16, chrome_amber.canvas, {208, 112, 192}},             // fg_magenta
        {font::fixed_8x16, chrome_amber.accent, Color::black()},              // option_active
    },
};

const Style surface_styles[Theme::MAX][surface_style_count] = {
    {
        {font::fixed_8x16, chrome_default.surface, chrome_default.text},
        {font::fixed_8x16, chrome_default.surface, chrome_default.text_dim},
        {font::fixed_8x16, chrome_default.surface, chrome_default.accent},
        {font::fixed_8x16, chrome_default.surface, chrome_default.accent_bright},
        {font::fixed_8x16, chrome_default.surface, chrome_default.alert},
    },
    {
        {font::fixed_8x16, chrome_yellow.surface, chrome_yellow.text},
        {font::fixed_8x16, chrome_yellow.surface, chrome_yellow.text_dim},
        {font::fixed_8x16, chrome_yellow.surface, chrome_yellow.accent},
        {font::fixed_8x16, chrome_yellow.surface, chrome_yellow.accent_bright},
        {font::fixed_8x16, chrome_yellow.surface, chrome_yellow.alert},
    },
    {
        {font::fixed_8x16, chrome_aqua.surface, chrome_aqua.text},
        {font::fixed_8x16, chrome_aqua.surface, chrome_aqua.text_dim},
        {font::fixed_8x16, chrome_aqua.surface, chrome_aqua.accent},
        {font::fixed_8x16, chrome_aqua.surface, chrome_aqua.accent_bright},
        {font::fixed_8x16, chrome_aqua.surface, chrome_aqua.alert},
    },
    {
        {font::fixed_8x16, chrome_green.surface, chrome_green.text},
        {font::fixed_8x16, chrome_green.surface, chrome_green.text_dim},
        {font::fixed_8x16, chrome_green.surface, chrome_green.accent},
        {font::fixed_8x16, chrome_green.surface, chrome_green.accent_bright},
        {font::fixed_8x16, chrome_green.surface, chrome_green.alert},
    },
    {
        {font::fixed_8x16, chrome_red.surface, chrome_red.text},
        {font::fixed_8x16, chrome_red.surface, chrome_red.text_dim},
        {font::fixed_8x16, chrome_red.surface, chrome_red.accent},
        {font::fixed_8x16, chrome_red.surface, chrome_red.accent_bright},
        {font::fixed_8x16, chrome_red.surface, chrome_red.alert},
    },
    {
        {font::fixed_8x16, chrome_dark.surface, chrome_dark.text},
        {font::fixed_8x16, chrome_dark.surface, chrome_dark.text_dim},
        {font::fixed_8x16, chrome_dark.surface, chrome_dark.accent},
        {font::fixed_8x16, chrome_dark.surface, chrome_dark.accent_bright},
        {font::fixed_8x16, chrome_dark.surface, chrome_dark.alert},
    },
    {
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.text},
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.text_dim},
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.accent},
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.accent_bright},
        {font::fixed_8x16, chrome_amber.surface, chrome_amber.alert},
    },
};

// Nothing in the application writes through status_active / bg_table_header, so the
// table stays in flash; the non-const pointer type is kept for ABI compatibility.
const Color theme_colors[Theme::MAX][2] = {
    {{0, 255, 0}, {0, 0, 255}},
    {{0, 255, 0}, {205, 205, 0}},
    {{0, 255, 0}, {0, 205, 205}},
    {{0, 255, 0}, {0, 205, 30}},
    {{0, 255, 0}, {205, 30, 0}},
    {{0, 255, 0}, {48, 48, 48}},
    {chrome_amber.ok, chrome_amber.border_muted},
};

void apply_theme_data(ThemeTemplate& theme, Theme::ThemeId id) {
    const Style* styles = theme_styles[id];
    for (size_t i = 0; i < style_count; i++) {
        theme.*style_fields[i] = const_cast<Style*>(&styles[i]);
    }
    theme.status_active = const_cast<Color*>(&theme_colors[id][0]);
    theme.bg_table_header = const_cast<Color*>(&theme_colors[id][1]);
}

Theme::ThemeId active_id = Theme::NextorixAmber;

}  // namespace

ThemeTemplate* Theme::current = nullptr;

void Theme::destroy() {
    if (current != nullptr)
        delete current;
    current = nullptr;
    active_id = NextorixAmber;
}

ThemeTemplate* Theme::getInstance() {
    if (current == nullptr) SetTheme(NextorixAmber);
    return Theme::current;
}

void Theme::SetTheme(ThemeId theme) {
    switch (theme) {
        case DefaultGrey:
        case Yellow:
        case Aqua:
        case Green:
        case Red:
        case Dark:
        case NextorixAmber:
            break;
        default:
            theme = DefaultGrey;
            break;
    }
    if (current != nullptr && theme == active_id) return;

    if (current != nullptr) delete current;
    switch (theme) {
        case Yellow:
            current = new ThemeYellow();
            break;
        case Aqua:
            current = new ThemeAqua();
            break;
        case Green:
            current = new ThemeGreen();
            break;
        case Red:
            current = new ThemeRed();
            break;
        case Dark:
            current = new ThemeDark();
            break;
        case NextorixAmber:
            current = new ThemeNextorixAmber();
            break;
        case DefaultGrey:
        default:
            current = new ThemeDefault();
            break;
    }
    active_id = theme;
}

const ThemeChrome& Theme::chrome() {
    getInstance();
    return *theme_chromes[active_id];
}

const Style* Theme::surface_style(SurfaceText tone) {
    getInstance();
    size_t index = static_cast<size_t>(tone);
    if (index >= surface_style_count) index = 0;
    return &surface_styles[active_id][index];
}

const Style* Theme::title_style() {
    return surface_style(SurfaceText::Accent);
}

Theme::ThemeId Theme::id() {
    return active_id;
}

ThemeTemplate::~ThemeTemplate() {}

ThemeDefault::ThemeDefault() {
    apply_theme_data(*this, Theme::DefaultGrey);
}

ThemeYellow::ThemeYellow() {
    apply_theme_data(*this, Theme::Yellow);
}

ThemeAqua::ThemeAqua() {
    apply_theme_data(*this, Theme::Aqua);
}

ThemeGreen::ThemeGreen() {
    apply_theme_data(*this, Theme::Green);
}

ThemeRed::ThemeRed() {
    apply_theme_data(*this, Theme::Red);
}

ThemeDark::ThemeDark() {
    apply_theme_data(*this, Theme::Dark);
}

ThemeNextorixAmber::ThemeNextorixAmber() {
    apply_theme_data(*this, Theme::NextorixAmber);
}

}  // namespace ui
