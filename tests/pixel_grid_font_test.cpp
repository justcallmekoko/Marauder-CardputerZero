#include "asset_manager.h"
#include "handheld_glyphs.h"

#include "lvgl.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::fprintf(stderr, "CHECK failed: %s at %s:%d\n", #condition, __FILE__, __LINE__); \
        std::abort(); \
    } \
} while (false)

int main() {
    lv_init();
    {
        app::AssetManager assets("marauder_cardputerzero");
        for (std::uint32_t size = 8; size <= 28; ++size) {
            auto* original = assets.load_font("Marauder-Handheld.ttf", size);
            auto* crisp = assets.load_standard_font(size);
            CHECK(original && crisp);
            CHECK(crisp->line_height >= original->line_height);
            CHECK(crisp->base_line >= original->base_line);
            CHECK(crisp->line_height - original->line_height <= 2);
            CHECK(crisp->base_line - original->base_line <= 1);

            for (std::uint32_t letter = 0x20; letter <= 0x7e; ++letter) {
                lv_font_glyph_dsc_t before{};
                lv_font_glyph_dsc_t after{};
                CHECK(lv_font_get_glyph_dsc(original, &before, letter, 0));
                CHECK(lv_font_get_glyph_dsc(crisp, &after, letter, 0));
                CHECK(after.adv_w >= before.adv_w);
                CHECK(after.adv_w >= after.ofs_x + after.box_w);
                CHECK(after.ofs_y >= -crisp->base_line);
                CHECK(after.ofs_y + after.box_h <= crisp->line_height - crisp->base_line);

                const auto& columns = app::handheld::kAsciiColumns[letter - 0x20];
                int first_col = 5;
                int first_row = 8;
                bool has_ink = false;
                for (int x = 0; x < 5; ++x) {
                    for (int row = 0; row < 8; ++row) {
                        if (!(columns[x] & (1u << row))) continue;
                        first_col = std::min(first_col, x);
                        first_row = std::min(first_row, row);
                        has_ink = true;
                    }
                }
                if (has_ink) {
                    CHECK(after.box_w && after.box_h);
                    auto* bitmap = static_cast<const lv_draw_buf_t*>(
                        lv_font_get_glyph_bitmap(&after, nullptr));
                    CHECK(bitmap);
                    CHECK(bitmap->header.cf == LV_COLOR_FORMAT_A8);
                    CHECK(bitmap->header.w == after.box_w);
                    CHECK(bitmap->header.h == after.box_h);
                    const auto* pixels = static_cast<const std::uint8_t*>(bitmap->data);
                    bool has_opaque_pixel = false;
                    for (std::uint32_t y = 0; y < after.box_h; ++y) {
                        for (std::uint32_t x = 0; x < after.box_w; ++x) {
                            const auto alpha = pixels[y * bitmap->header.stride + x];
                            CHECK(alpha == 0 || alpha == 255);
                            has_opaque_pixel |= alpha == 255;
                            // Native and 2x sizes must preserve every design pixel.
                            if (size == 10 || size == 20) {
                                const int scale = size / 10;
                                const int source_x = first_col + x / scale;
                                const int source_row = first_row + y / scale;
                                const bool expected = source_x < 5 &&
                                    (columns[source_x] & (1u << source_row));
                                CHECK((alpha == 255) == expected);
                            }
                        }
                    }
                    CHECK(has_opaque_pixel);
                }
                else {
                    CHECK(!after.box_w && !after.box_h);
                }
                lv_font_glyph_release_draw_data(&after);
                lv_font_glyph_release_draw_data(&before);
            }
        }
        lv_point_t credit_size{};
        lv_text_get_size(&credit_size, "© OSM contributors", assets.load_standard_font(8),
                         0, 0, 1000, LV_TEXT_FLAG_NONE);
        CHECK(credit_size.x <= 120);
    }
    lv_deinit();
}
