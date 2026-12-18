// SPDX-License-Identifier: AGPL-3.0-only
#include "pixel_grid_font.h"

#include "handheld_glyphs.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>

namespace app {
namespace {
constexpr std::uint32_t kFirst = 0x20;
constexpr std::uint32_t kLast = 0x7e;

// The TTF uses 100-unit squares in a 1000-unit em. glcdfont row 6 ends at
// the baseline; row 7 is the descender. Sizes below 10 keep a whole pixel
// per source square so punctuation and narrow strokes remain legible.
int edge(int source, int size) {
    const int scaled_size = std::max(size, 10);
    const int magnitude = (std::abs(source) * scaled_size + 5) / 10;
    return source < 0 ? -magnitude : magnitude;
}

struct Bounds {
    int left = 5;
    int right = -1;
    int first_row = 8;
    int last_row = -1;

    bool has_ink() const { return right >= left && last_row >= first_row; }
};

Bounds ink_bounds(const std::array<std::uint8_t, 5>& columns) {
    Bounds bounds;
    for (int x = 0; x < 5; ++x) {
        for (int row = 0; row < 8; ++row) {
            if (!(columns[x] & (1u << row))) continue;
            bounds.left = std::min(bounds.left, x);
            bounds.right = std::max(bounds.right, x);
            bounds.first_row = std::min(bounds.first_row, row);
            bounds.last_row = std::max(bounds.last_row, row);
        }
    }
    return bounds;
}
} // namespace

PixelGridFont::PixelGridFont(lv_font_t* metrics, const lv_font_t* fallback, std::uint32_t size)
    : metrics_(metrics), font_(*metrics), size_(size) {
    font_.get_glyph_dsc = glyph_dsc;
    font_.get_glyph_bitmap = glyph_bitmap;
    font_.release_glyph = nullptr;
    font_.fallback = fallback;
    font_.dsc = nullptr;
    font_.user_data = this;
    font_.static_bitmap = 0;
    font_.kerning = LV_FONT_KERNING_NONE;
    // FreeType's fractional metrics can leave less than a full pixel for the
    // top row or descender. Keep the original metrics unless the source grid
    // needs one more row to remain inside the LVGL line box.
    font_.base_line = std::max<int32_t>(font_.base_line, -edge(-1, size_));
    font_.line_height = std::max<int32_t>(font_.line_height,
                                          font_.base_line + edge(7, size_));

    // LVGL may draw on worker threads. Populate the small, fixed ASCII cache
    // on the UI thread so bitmap lookups are immutable during rendering.
    for (std::uint32_t letter = kFirst; letter <= kLast; ++letter) {
        const auto& columns = handheld::kAsciiColumns[letter - kFirst];
        const auto bounds = ink_bounds(columns);
        if (!bounds.has_ink()) continue;
        const int left = edge(bounds.left, size_);
        const int right = edge(bounds.right + 1, size_);
        const int bottom = edge(6 - bounds.last_row, size_);
        const int top = edge(7 - bounds.first_row, size_);
        auto* bitmap = lv_draw_buf_create(right - left, top - bottom, LV_COLOR_FORMAT_A8, 0);
        if (!bitmap) continue;
        lv_draw_buf_clear(bitmap, nullptr);
        auto* pixels = static_cast<std::uint8_t*>(bitmap->data);
        for (int x = bounds.left; x <= bounds.right; ++x) {
            for (int row = bounds.first_row; row <= bounds.last_row; ++row) {
                if (!(columns[x] & (1u << row))) continue;
                for (int dx = edge(x, size_); dx < edge(x + 1, size_); ++dx) {
                    for (int dy = edge(6 - row, size_); dy < edge(7 - row, size_); ++dy) {
                        pixels[(top - dy - 1) * bitmap->header.stride + dx - left] = 0xff;
                    }
                }
            }
        }
        lv_draw_buf_flush_cache(bitmap, nullptr);
        bitmaps_[letter - kFirst] = bitmap;
    }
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

    const auto bounds = ink_bounds(handheld::kAsciiColumns[letter - kFirst]);
    if (bounds.has_ink()) {
        out->ofs_x = edge(bounds.left, self->size_);
        out->ofs_y = edge(6 - bounds.last_row, self->size_);
        out->box_w = edge(bounds.right + 1, self->size_) - out->ofs_x;
        out->box_h = edge(7 - bounds.first_row, self->size_) - out->ofs_y;
    }
    else {
        out->box_w = 0;
        out->box_h = 0;
        out->ofs_x = 0;
        out->ofs_y = 0;
    }
    out->adv_w = std::max<int>(out->adv_w, edge(6, self->size_));
    out->gid.index = letter;
    out->format = LV_FONT_GLYPH_FORMAT_A8;
    out->entry = nullptr;
    return true;
}

const void* PixelGridFont::glyph_bitmap(lv_font_glyph_dsc_t* glyph, lv_draw_buf_t* scratch) {
    LV_UNUSED(scratch);
    const auto letter = glyph->gid.index;
    if (letter < kFirst || letter > kLast) return nullptr;
    const auto* self = static_cast<PixelGridFont*>(glyph->resolved_font->user_data);
    return self->bitmaps_[letter - kFirst];
}

} // namespace app
