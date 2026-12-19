/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2025 zxkmm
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

#include "ui_spectrum.hpp"

#include "portapack.hpp"
using namespace portapack;

#include "baseband_api.hpp"

#include <algorithm>
#include <string_view>
#include <array>

namespace ui {
namespace spectrum {

/* AudioSpectrumView ******************************************************/

AudioSpectrumView::AudioSpectrumView(
    const Rect parent_rect)
    : View{parent_rect} {
    set_focusable(true);

    add_children({&labels,
                  &field_frequency,
                  &waveform});

    field_frequency.on_change = [this](int32_t) {
        set_dirty();
    };
    field_frequency.set_value(0);
}

void AudioSpectrumView::paint(Painter& painter) {
    const auto r = screen_rect();

    painter.fill_rectangle(r, Theme::getInstance()->bg_darkest->background);

    // if( !spectrum_sampling_rate ) return;

    // Cursor
    const Rect r_cursor{
        field_frequency.value() / (48000 / screen_width), r.bottom() - 32 - cursor_band_height,
        1, cursor_band_height};
    painter.fill_rectangle(
        r_cursor,
        Theme::chrome().accent);
}

void AudioSpectrumView::on_audio_spectrum(const AudioSpectrum* spectrum) {
    for (size_t i = 0; i < spectrum->db.size(); i++)
        audio_spectrum[i] = ((int16_t)spectrum->db[i] - 127) * 256;
    waveform.set_dirty();
}

/* FrequencyScale ********************************************************/

void FrequencyScale::on_show() {
    clear();
}

void FrequencyScale::set_spectrum_sampling_rate(const int new_sampling_rate) {
    const int rate = std::max(new_sampling_rate, 0);
    if (spectrum_sampling_rate != rate) {
        spectrum_sampling_rate = rate;
        set_dirty();
    }
}

void FrequencyScale::set_channel_filter(
    const int offset,
    const int low_frequency,
    const int high_frequency,
    const int transition) {
    const bool shape_changed =
        (channel_filter_low_frequency != low_frequency) ||
        (channel_filter_high_frequency != high_frequency) ||
        (channel_filter_transition != transition);
    const bool offset_changed = channel_filter_offset != offset;

    if (shape_changed) {
        channel_filter_offset = offset;
        channel_filter_low_frequency = low_frequency;
        channel_filter_high_frequency = high_frequency;
        channel_filter_transition = transition;
        set_dirty();
    } else if (offset_changed) {
        const auto old_offset = channel_filter_offset;
        channel_filter_offset = offset;
        if (live_tuning && spectrum_sampling_rate && drawn())
            redraw_filter_cursor(old_offset);
        else
            set_dirty();
    }
}

void FrequencyScale::set_cursor_position(const int32_t position) {
    cursor_position = position;

    cursor_position = std::min<int32_t>(cursor_position, screen_width / 2 - 1);
    cursor_position = std::max<int32_t>(cursor_position, -1 * screen_width / 2);

    set_dirty();
}

void FrequencyScale::paint(Painter& painter) {
    const auto r = screen_rect();

    clear_background(painter, r);

    if (!spectrum_sampling_rate) {
        // Can't draw without non-zero scale.
        return;
    }

    draw_filter_ranges(painter, r);
    draw_frequency_ticks(painter, r);

    if (!live_tuning && r.height() >= filter_band_height) {
        const int center = r.left() + r.width() / 2 + cursor_position;
        const int left = std::max<int>(r.left(), center - 2);
        const int right = std::min<int>(r.right(), center + 3);
        if (left < right)
            painter.fill_rectangle({left, r.bottom() - filter_band_height, right - left, filter_band_height}, Theme::chrome().accent);
    }
}

void FrequencyScale::clear() {
    spectrum_sampling_rate = 0;
    set_dirty();
}

void FrequencyScale::clear_background(Painter& painter, const Rect r) {
    painter.fill_rectangle(r, Theme::getInstance()->bg_darkest->background);
}

namespace {

// One FFT bin per LCD column, with DC at the centre. The regular path fits
// in 32 bits. Keep the wider product for high rates or off-screen filters.
int bin_position(int hz, int bins, int rate) {
    if (hz >= -INT32_MAX / 256 && hz <= INT32_MAX / 256 && bins == 256)
        return hz * bins / rate;
    const int64_t position = static_cast<int64_t>(hz) * bins / rate;
    return static_cast<int>(std::clamp<int64_t>(position, -32767, 32767));
}

struct ScaleTick {
    int pixels;
    size_t length;
};

// ceil(rate / 4) rounded up to one significant digit. Only one pair of
// non-central ticks can lie strictly inside the Nyquist interval.
ScaleTick scale_tick(int rate, int bins, char* label) {
    if (rate <= 0) return {};
    int magnitude = 1;
    int power = 0;
    while (rate / 4 >= 10 * magnitude) {
        magnitude *= 10;
        ++power;
    }
    const int digit = 1 + (rate - 1) / (4 * magnitude);
    const int hz = digit * magnitude;
    if (hz >= rate / 2) return {};

    size_t length = 0;
    if (label) {
        if (digit == 10) label[length++] = '1';
        label[length++] = digit == 10 ? '0' : static_cast<char>('0' + digit);
        const int zeros = power >= 6 ? power - 6 : power >= 3 ? power - 3
                                                              : power;
        for (int i = 0; i < zeros; ++i) label[length++] = '0';
        if (power >= 3) label[length++] = power >= 6 ? 'M' : 'k';
    }
    return {bin_position(hz, bins, rate), length};
}

}  // namespace

void FrequencyScale::draw_frequency_ticks(Painter& painter, const Rect r) {
    const auto x_center = r.width() / 2;
    const Color tick_color = Theme::chrome().border;
    const Style label_style{style().font, style().background, Theme::chrome().text_dim};

    const Rect tick{r.left() + x_center, r.top(), 1, r.height()};
    painter.fill_rectangle(tick, tick_color);

    char label[5];
    const auto tick_info = scale_tick(spectrum_sampling_rate, spectrum_bins, label);
    if (!tick_info.pixels) return;

    const int low = tick.left() - tick_info.pixels;
    const int high = tick.left() + tick_info.pixels;
    const int width = tick_info.length * label_style.font.char_width();
    const std::string_view text{label, tick_info.length};
    if (low >= r.left() && high < r.right()) {
        painter.fill_rectangle({low, r.top(), 1, r.height()}, tick_color);
        painter.fill_rectangle({high, r.top(), 1, r.height()}, tick_color);
        if (width + 2 < tick_info.pixels) {
            painter.draw_string({low + 2, r.top()}, label_style, text);
            painter.draw_string({high - 2 - width, r.top()}, label_style, text);
        }
    }
}

void FrequencyScale::redraw_filter_cursor(const int old_offset) {
    const auto r = screen_rect();
    if (spectrum_sampling_rate <= 0 || r.height() < filter_band_height) return;
    const auto bin = [&](int hz) { return bin_position(hz, spectrum_bins, spectrum_sampling_rate); };
    const int center = r.left() + r.width() / 2;
    const int before = bin(old_offset);
    const int after = bin(channel_filter_offset);
    const int trans = std::max(0, bin(channel_filter_transition));
    const int left = std::max<int>(r.left(), center + std::min(before, after) + bin(channel_filter_low_frequency) - trans);
    const int right = std::min<int>(r.right(), center + std::max(before, after) + bin(channel_filter_high_frequency) + trans);
    if (left >= right) return;
    const Rect dirty{left, r.bottom() - filter_band_height, right - left, filter_band_height};

    Painter painter;
    painter.fill_rectangle(dirty, Theme::getInstance()->bg_darkest->background);
    draw_filter_ranges(painter, r);
    restore_tick_lines(painter, r, dirty);
}

void FrequencyScale::restore_tick_lines(
    Painter& painter,
    const Rect r,
    const Rect dirty) {
    const auto draw_if_dirty = [&](const Coord x) {
        if (x >= dirty.left() && x < dirty.right()) {
            painter.fill_rectangle(
                {x, dirty.top(), 1, dirty.height()},
                Theme::chrome().border);
        }
    };

    const auto x_center = r.left() + r.width() / 2;
    draw_if_dirty(x_center);

    const auto pixels = scale_tick(spectrum_sampling_rate, spectrum_bins, nullptr).pixels;
    if (pixels) {
        draw_if_dirty(x_center - pixels);
        draw_if_dirty(x_center + pixels);
    }
}

void FrequencyScale::draw_filter_ranges(Painter& painter, const Rect r) {
    if (channel_filter_low_frequency >= channel_filter_high_frequency || r.height() < filter_band_height) return;
    const auto bin = [&](int hz) { return bin_position(hz, spectrum_bins, spectrum_sampling_rate); };
    const int center = r.left() + r.width() / 2 + bin(channel_filter_offset);
    const int low = center + bin(channel_filter_low_frequency);
    const int high = center + bin(channel_filter_high_frequency);
    const int trans = std::max(0, bin(channel_filter_transition));
    const auto fill = [&](int left, int right, Color color) {
        left = std::max<int>(r.left(), left);
        right = std::min<int>(r.right(), right);
        if (left < right)
            painter.fill_rectangle({left, r.bottom() - filter_band_height, right - left, filter_band_height}, color);
    };
    const auto& chrome = Theme::chrome();
    if (trans) {
        fill(low - trans, low, chrome.border);
        fill(high, high + trans, chrome.border);
    }
    fill(low, high, chrome.ok);
}

void FrequencyScale::on_focus() {
    set_dirty();
}

void FrequencyScale::on_blur() {
    set_dirty();
}

bool FrequencyScale::on_encoder(const EncoderEvent delta) {
    if (live_tuning) {
        if (on_select) on_select(delta);
        return true;
    }

    const int64_t next = static_cast<int64_t>(cursor_position) + delta;
    set_cursor_position(static_cast<int32_t>(std::clamp<int64_t>(next, -screen_width / 2, screen_width / 2 - 1)));

    return true;
}

bool FrequencyScale::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        if (on_select) {
            const int hz = static_cast<int64_t>(cursor_position) * spectrum_sampling_rate / spectrum_bins;
            cursor_position = 0;
            set_dirty();
            if (!live_tuning) on_select(hz);
            return true;
        }
    }

    return false;
}

bool FrequencyScale::on_touch(const TouchEvent touch) {
    if (touch.type == TouchEvent::Type::Start && on_select && spectrum_sampling_rate > 0) {
        const auto r = screen_rect();
        const int x = touch.point.x() - r.left() - r.width() / 2;
        const int64_t hz = static_cast<int64_t>(x) * spectrum_sampling_rate / spectrum_bins;
        if (live_tuning) {
            // Analog Audio consumes tuning steps, not Hz. The passband may
            // already be displaced from the FFT centre by sliding tuning.
            const auto step = receiver_model.frequency_step();
            if (step > 0 && step <= INT32_MAX) {
                const auto offset = hz - channel_filter_offset;
                const auto steps = (offset + (offset < 0 ? -step / 2 : step / 2)) / step;
                if (steps && steps >= INT32_MIN && steps <= INT32_MAX) on_select(static_cast<int32_t>(steps));
            }
        } else {
            on_select(static_cast<int32_t>(hz));
        }
    }
    return true;
}

/* WaterfallWidget *********************************************************/
// TODO: buffer and use "paint" instead of immediate drawing would help with
// preventing flicker from drawing. Would use more RAM however.

void WaterfallWidget::on_show() {
    const auto screen_r = screen_rect();
    display.scroll_set_area(screen_r.top(), screen_r.bottom());

    clear();
}

void WaterfallWidget::on_hide() {
    /* TODO: Clear region to eliminate brief flash of content at un-shifted
     * position?
     */
    display.scroll_disable();
    clear();
}

void WaterfallWidget::on_channel_spectrum(
    const ChannelSpectrum& spectrum) {
    // The two contiguous FFT halves share one LCD write window. Map bins
    // directly through the palette without allocating or copying a pixel row.
    const size_t width = screen_width;
    const size_t left = width / 2;
    const size_t right = width - left;
    if (!width || right > spectrum.db.size()) return;
    const auto draw_y = display.scroll(1);
    display.start_pixels({0, draw_y, static_cast<int>(width), 1});
    display.stream_pixels_lut(spectrum.db.data() + spectrum.db.size() - left, gradient.lut.data(), left);
    display.stream_pixels_lut(spectrum.db.data(), gradient.lut.data(), right);
}

bool WaterfallWidget::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::Start) {
        if (on_touch_select) {
            on_touch_select(event.point.x(), event.point.y());
        }
    }
    return true;
}

void WaterfallWidget::clear() {
    display.fill_rectangle(
        screen_rect(),
        Color::black());
}

/* WaterfallView *******************************************************/

WaterfallView::WaterfallView(const bool cursor) {
    add_children({&waterfall_widget,
                  &frequency_scale});

    frequency_scale.set_focusable(cursor);

    // Making the event climb up all the way up to here kinda sucks
    frequency_scale.on_select = [this](int32_t offset) {
        if (on_select) on_select(offset);
    };

    waterfall_widget.on_touch_select = [this](int32_t x, int32_t y) {
        if (y * 10 > screen_height * 9) return;  // prevent ghost touch

        frequency_scale.focus();  // focus on frequency scale to show cursor

        if (sampling_rate) {
            const int32_t cursor_position = x - (screen_width / 2);
            if (!frequency_scale.is_live_tuning()) {
                // screen x to frequency scale x, NB we need two widgets align
                frequency_scale.set_cursor_position(cursor_position);
            }
        }
    };

    load_gradient();
}

void WaterfallView::load_gradient() {
    if (!waterfall_widget.gradient.load_file(default_gradient_file)) {
        waterfall_widget.gradient.set_default();
    }
}

void WaterfallView::on_show() {
    start();
}

void WaterfallView::on_hide() {
    stop();
}

void WaterfallView::start() {
    if (!running_) {
        baseband::spectrum_streaming_start();
        running_ = true;
    }
}

void WaterfallView::stop() {
    if (running_) {
        baseband::spectrum_streaming_stop();
        running_ = false;
    }
    this->channel_fifo = nullptr;
    this->audio_spectrum_data = nullptr;
    this->audio_spectrum_update = false;
}

void WaterfallView::show_audio_spectrum_view(const bool show) {
    if (!show) {
        audio_spectrum_update = false;
        audio_spectrum_data = nullptr;
    }

    if ((audio_spectrum_view && show) || (!audio_spectrum_view && !show)) return;

    if (show) {
        audio_spectrum_view = std::make_unique<AudioSpectrumView>(audio_spectrum_view_rect);
        add_child(audio_spectrum_view.get());
        update_widgets_rect();
    } else {
        remove_child(audio_spectrum_view.get());
        audio_spectrum_view.reset();
        update_widgets_rect();
    }
}

void WaterfallView::update_widgets_rect() {
    if (audio_spectrum_view) {
        frequency_scale.set_parent_rect({0, audio_spectrum_height, screen_rect().width(), scale_height});
        waterfall_widget.set_parent_rect(waterfall_reduced_rect);
    } else {
        frequency_scale.set_parent_rect({0, 0, screen_rect().width(), scale_height});
        waterfall_widget.set_parent_rect(waterfall_normal_rect);
    }
    waterfall_widget.on_show();
}

void WaterfallView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);

    waterfall_normal_rect = {0, scale_height, new_parent_rect.width(), new_parent_rect.height() - scale_height};
    waterfall_reduced_rect = {0, audio_spectrum_height + scale_height, new_parent_rect.width(), new_parent_rect.height() - scale_height - audio_spectrum_height};

    update_widgets_rect();
}

void WaterfallView::on_channel_spectrum(const ChannelSpectrum& spectrum) {
    waterfall_widget.on_channel_spectrum(spectrum);
    sampling_rate = spectrum.sampling_rate;
    frequency_scale.set_spectrum_sampling_rate(sampling_rate);
    frequency_scale.set_channel_filter(
        spectrum.channel_filter_offset,
        spectrum.channel_filter_low_frequency,
        spectrum.channel_filter_high_frequency,
        spectrum.channel_filter_transition);
}

void WaterfallView::on_audio_spectrum() {
    if (!audio_spectrum_view || !audio_spectrum_data)
        return;
    audio_spectrum_view->on_audio_spectrum(audio_spectrum_data);
}

} /* namespace spectrum */

uint32_t filter_bandwidth_for_sampling_rate(int32_t sampling_rate) {
    switch (sampling_rate) {   // Use the var fs (sampling_rate) to set up BPF aprox < fs_max / 2 by Nyquist theorem.
        case 0 ... 3'500'000:  // BW Captured range BW (<=250K) : fs = 8x250k = 2000k, 16x150k = 2400k, 16x100k=1600k,
                               // 32x75k = 2400k, 32x50k=1600, 32x32k=1024, 64x25k = 1600k, 64x16k = 1024k, 64x12k5 = 800k.
            return 1'750'000;  // Minimum BPF MAX2837 for all those lower BW options.

        case 4'000'000 ... 7'000'000:  // OVS x8, BW capture range (500k...750kHz max) fs_max = 8 x 750k = 6Mhz
                                       // BW 500k...750kHz, ex. 500kHz (fs = 8 x BW = 4Mhz), BW 600kHz (fs = 4,8Mhz), BW 750 kHz (fs = 6Mhz).
            return 2'500'000;          // In some IC, MAX2837 appears as 2250000, but both work similarly.

        case 7'000'001 ... 10'000'000:  // OVS x8 and x4, BW capture 1Mhz fs = 8 x 1Mhz = 8Mhz. (1Mhz showed slightly higher noise background).
            return 3'500'000;           // some low SD cards, if not showing avg. writing speed >4MB/sec, they will produce sammples drop at REC with 1MB and C16 format.

        case 12'000'000 ... 14'000'000:  // OVS x4, BW capture 3Mhz, fs = 4 x 3Mhz = 12Mhz
                                         // Good BPF, good matching, we have some periodical M4 % samples drop.
            return 5'000'000;

        case 16'000'000:  // OVS x4, BW capture 4Mhz, fs = 4 x 4Mhz = 16Mhz
                          // Good BPF, good matching, we have some periodical M4 % samples drop.
            return 5'500'000;

        case 18'000'000:  // OVS x4, BW capture 4,5Mhz, fs = 4 x 4,5Mhz = 18Mhz
                          // Good BPF, good matching, we have some periodical M4 % samples drop.
            return 6'000'000;

        case 20'000'000:  // OVS x4, BW capture 5Mhz, fs = 4 x 5Mhz = 20Mhz
                          // Good BPF, good matching, we have some periodical M4 % samples drop.
            return 7'000'000;

        default:  // BW capture 5,5Mhz, fs = 4 x 5,5Mhz = 22Mhz max ADC sampling and others.
                  // We tested also 9Mhz FPB slightly too much noise floor, better at 8Mhz.
            return 8'000'000;
    }
}

} /* namespace ui */
