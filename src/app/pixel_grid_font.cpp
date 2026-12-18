// SPDX-License-Identifier: MIT
#include "pixel_grid_font.h"

#include "handheld_glyphs.h"

#include <algorithm>
#include <cstddef>

namespace app {
namespace {
constexpr std::uint32_t kFirst = 0x20;
constexpr std::uint32_t kLast = 0x7e;

// A sample at each output pixel centre keeps the 5x7 source pixels connected
// at fractional scales. The sixth source column is the font's blank spacing.
int source_position(int output, int output_size, int source_size) {
    return ((2 * output + 1) * source_size) / (2 * output_size);
}
} // namespace

PixelGridFont::PixelGridFont(lv_font_t* metrics, const lv_font_t* fallback)
    : metrics_(metrics), font_(*metrics) {
    font_.get_glyph_dsc = glyph_dsc;
    font_.get_glyph_bitmap = glyph_bitmap;
    font_.release_glyph = nullptr;
    font_.fallback = fallback;
    font_.dsc = nullptr;
    font_.user_data = this;
    font_.static_bitmap = 0;
}

PixelGridFont::~PixelGridFont() {
    for (auto* bitmap : bitmaps_) {
        if (bitmap) lv_draw_buf_destroy(bitmap);
    }
}

bool PixelGridFont::glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* out,
                              std::uint32_t letter, std::uint32_t next) {
    if (letter < kFirst || letter > kLast) return false;
    auto* self = static_cast<PixelGridFont*>(font->user_data);
    if (!self->metrics_->get_glyph_dsc(self->metrics_, out, letter, next) || out->is_placeholder)
        return false;
    out->gid.index = letter;
    out->format = LV_FONT_GLYPH_FORMAT_A8;
    out->entry = nullptr;
    return true;
}

const void* PixelGridFont::glyph_bitmap(lv_font_glyph_dsc_t* glyph, lv_draw_buf_t* scratch) {
    LV_UNUSED(scratch);
    const auto letter = glyph->gid.index;
    if (letter < kFirst || letter > kLast || !glyph->box_w || !glyph->box_h) return nullptr;
    auto* self = static_cast<PixelGridFont*>(glyph->resolved_font->user_data);
    auto& cached = self->bitmaps_[letter - kFirst];
    if (cached) return cached;

    const auto& columns = handheld::kAsciiColumns[letter - kFirst];
    int first_row = 8;
    int last_row = -1;
    for (int row = 0; row < 8; ++row) {
        for (auto column : columns) {
            if (column & (1u << row)) {
                first_row = std::min(first_row, row);
                last_row = row;
            }
        }
    }
    if (last_row < first_row) return nullptr;

    auto* bitmap = lv_draw_buf_create(glyph->box_w, glyph->box_h, LV_COLOR_FORMAT_A8, 0);
    if (!bitmap) return nullptr;
    lv_draw_buf_clear(bitmap, nullptr);
    auto* pixels = static_cast<std::uint8_t*>(bitmap->data);
    const auto source_height = last_row - first_row + 1;
    for (int y = 0; y < glyph->box_h; ++y) {
        const int source_y = first_row + source_position(y, glyph->box_h, source_height);
        for (int x = 0; x < glyph->box_w; ++x) {
            const int source_x = source_position(x, glyph->box_w, 6);
            if (source_x < 5 && (columns[source_x] & (1u << source_y))) {
                pixels[y * bitmap->header.stride + x] = 0xff;
            }
        }
    }
    lv_draw_buf_flush_cache(bitmap, nullptr);
    cached = bitmap;
    return cached;
}

} // namespace app
