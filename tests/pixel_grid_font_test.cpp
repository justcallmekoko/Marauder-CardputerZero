#include "asset_manager.h"
#include "lvgl.h"

#include <cassert>
#include <cstdint>

int main() {
    lv_init();
    {
        app::AssetManager assets("marauder_cardputerzero");
        for (std::uint32_t size = 8; size <= 28; ++size) {
            auto* original = assets.load_font("Marauder-Handheld.ttf", size);
            auto* crisp = assets.load_standard_font(size);
            assert(original && crisp);
            assert(original->line_height == crisp->line_height);
            assert(original->base_line == crisp->base_line);

            for (std::uint32_t letter = 0x20; letter <= 0x7e; ++letter) {
                lv_font_glyph_dsc_t before{};
                lv_font_glyph_dsc_t after{};
                assert(lv_font_get_glyph_dsc(original, &before, letter, 0));
                assert(lv_font_get_glyph_dsc(crisp, &after, letter, 0));
                assert(before.adv_w == after.adv_w);
                assert(before.ofs_x == after.ofs_x);
                assert(before.ofs_y == after.ofs_y);
                assert(before.box_w == after.box_w);
                assert(before.box_h == after.box_h);

                if (after.box_w && after.box_h) {
                    auto* bitmap = static_cast<const lv_draw_buf_t*>(
                        lv_font_get_glyph_bitmap(&after, nullptr));
                    assert(bitmap);
                    assert(bitmap->header.cf == LV_COLOR_FORMAT_A8);
                    assert(bitmap->header.w == after.box_w);
                    assert(bitmap->header.h == after.box_h);
                    const auto* pixels = static_cast<const std::uint8_t*>(bitmap->data);
                    for (std::uint32_t y = 0; y < after.box_h; ++y) {
                        for (std::uint32_t x = 0; x < after.box_w; ++x) {
                            const auto alpha = pixels[y * bitmap->header.stride + x];
                            assert(alpha == 0 || alpha == 255);
                        }
                    }
                }
                lv_font_glyph_release_draw_data(&after);
                lv_font_glyph_release_draw_data(&before);
            }
        }
    }
    lv_deinit();
}
