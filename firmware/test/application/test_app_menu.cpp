// SPDX-License-Identifier: GPL-2.0-or-later
#include "doctest.h"
#include "ui/ui_app_menu.hpp"
#include "ui/ui_nx_mark.hpp"
#include "bitmap.hpp"

using namespace ui::app_menu;

TEST_CASE("The shared 16px title icon uses the boot logo contours") {
    uint16_t rows[16]{};
    ui::nx_mark::rasterize(13, [&](int y, int first, int end) {
        REQUIRE(first >= 0);
        REQUIRE(end <= 14);
        for (int x = first; x < end; ++x) rows[y + 1] |= 1u << (x + 1);
    });
    for (int y = 0; y < 16; ++y) {
        const auto* p = ui::bitmap_titlebar_image.data + 2 * y;
        CHECK(rows[y] == (p[0] | (p[1] << 8)));
    }
}

TEST_CASE("The Nextorix mark has a clear diagonal gap and a square arrowhead") {
    for (int h : {13, 76, 104}) {
        const int w = ui::nx_mark::width(h);
        bool pixels[104][112]{};
        REQUIRE(w <= 112);
        ui::nx_mark::rasterize(h, [&](int y, int first, int end) {
            REQUIRE(first >= 0);
            REQUIRE(end <= w);
            for (int x = first; x < end; ++x) pixels[y][x] = true;
        });
        for (int y = h / 2; y < h; ++y) {
            CHECK_FALSE(pixels[y][h - y - 1]);
            CHECK(pixels[y][h - y]);
        }
        if (h == 13) continue;
        const int length = h == 76 ? 19 : 26;
        const int stroke = h == 76 ? 5 : 7;
        for (int i = 0; i <= length; ++i) {
            CHECK(pixels[0][w - i - 1] == (i < length));
            CHECK(pixels[i][w - 1] == (i < length));
        }
        for (int i = 0; i <= stroke; ++i) {
            CHECK(pixels[i][w - length] == (i < stroke));
            CHECK(pixels[length - 1][w - i - 1] == (i < stroke));
        }
    }
}

TEST_CASE("App search accepts display names, command IDs and SD stems") {
    std::string query{" AdS_b- "};
    normalize(query);
    CHECK(query == "adsb");
    CHECK(name_contains("ADS-B", query));
    CHECK(name_contains("adsbrx", query));
    CHECK(name_contains("My ADS_B RX", query));
    CHECK_FALSE(name_contains("ad search", query));
    CHECK_FALSE(name_contains(nullptr, query));
    query = " _-- ";
    normalize(query);
    CHECK_FALSE(name_contains("Anything", query));
}

TEST_CASE("List capacity stays balanced on short and tall screens") {
    CHECK(rows_per_page(0, 10) == 0);
    CHECK(rows_per_page(12, 0) == 0);
    CHECK(rows_per_page(10, 10) == 10);
    CHECK(rows_per_page(11, 10) == 6);
    for (int limit : {10, 14}) {
        for (int n = 1; n <= 256; ++n) {
            const auto rows = rows_per_page(n, limit);
            REQUIRE(rows > 0);
            CHECK(rows <= limit);
            CHECK((n - 1) / rows == (n - 1) / limit);
        }
    }
}

TEST_CASE("Paging requires a deliberate horizontal swipe") {
    CHECK(swipe_page(-45, 15, 228) == 1);
    CHECK(swipe_page(45, -15, 228) == -1);
    CHECK(swipe_page(44, 0, 228) == 0);
    CHECK(swipe_page(45, 16, 228) == 0);
    CHECK(swipe_page(0, 80, 228) == 0);
    CHECK(swipe_page(50, 0, 308) == 0);
}

TEST_CASE("Status icons leave the terminal rule clear") {
    using namespace ui;
    for (const auto* icon : {&bitmap_titlebar_image, &bitmap_icon_previous, &bitmap_icon_search,
                             &bitmap_icon_camera, &bitmap_icon_sleep, &bitmap_icon_stealth,
                             &bitmap_icon_upconvert, &bitmap_icon_downconvert,
                             &bitmap_icon_biast_on, &bitmap_icon_biast_off, &bitmap_icon_clk_ext,
                             &bitmap_icon_clk_pp, &bitmap_icon_clk_int, &bitmap_icon_speaker,
                             &bitmap_icon_speaker_and_headphones, &bitmap_icon_speaker_mute,
                             &bitmap_icon_speaker_and_headphones_mute, &bitmap_sd_card_ok,
                             &bitmap_sd_card_unknown, &bitmap_sd_card_error, &bitmap_icon_pocsag,
                             &bitmap_icon_notice, &bitmap_icon_confirm, &bitmap_icon_warning,
                             &bitmap_icon_batt_icon, &bitmap_icon_batt_text}) {
        CHECK(icon->size.width() == 16);
        CHECK(icon->size.height() == 16);
        CHECK(icon->data[0] == 0);
        CHECK(icon->data[1] == 0);
        CHECK(icon->data[30] == 0);
        CHECK(icon->data[31] == 0);
    }
}

TEST_CASE("App category hints are scoped to the file, timestamp and slot") {
    CategoryIndex index;
    const auto key = CategoryIndex::key(u"test.ppma", 12000, 123, 456);
    CHECK(index.lookup(0, key) == CategoryIndex::unknown);
    index.put(0, key, 0);
    CHECK(index.lookup(0, key) == 0);
    CHECK(index.lookup(1, key) == CategoryIndex::unknown);
    CHECK(index.lookup(0, CategoryIndex::key(u"test.ppmp", 12000, 123, 456)) == CategoryIndex::unknown);
    CHECK(index.lookup(0, CategoryIndex::key(u"test.ppma", 11999, 123, 456)) == CategoryIndex::unknown);
    CHECK(index.lookup(0, CategoryIndex::key(u"test.ppma", 12000, 124, 456)) == CategoryIndex::unknown);
    CHECK(index.lookup(0, CategoryIndex::key(u"test.ppma", 12000, 123, 457)) == CategoryIndex::unknown);
    index.put(CategoryIndex::capacity - 1, key, 12);
    index.put(CategoryIndex::capacity, key, 7);
    CHECK(index.lookup(CategoryIndex::capacity - 1, key) == 12);
    CHECK(index.lookup(CategoryIndex::capacity, key) == CategoryIndex::unknown);
    index.clear();
    CHECK(index.lookup(0, key) == CategoryIndex::unknown);
    CHECK(index.lookup(CategoryIndex::capacity - 1, key) == CategoryIndex::unknown);
}

TEST_CASE("Focus sweep moves monotonically and stops at the edge") {
    for (int width : {80, 111, 184, 227, 320}) {
        int prev = 0;
        for (int i = 0; i < sweep_frames; ++i) {
            const int x = sweep_offset(width, i);
            CHECK(x >= prev);
            CHECK(x <= width);
            prev = x;
        }
        CHECK(sweep_offset(width, 0) == 0);
        CHECK(prev == width);
    }
}
