// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "lvgl.h"

#include <array>
#include <cstdint>

namespace app {

// Renders the existing Marauder-Handheld glyph grid without fractional alpha.
// FreeType still supplies the requested size's advance, bearing and line metrics.
class PixelGridFont {
public:
    PixelGridFont(lv_font_t* metrics, const lv_font_t* fallback, std::uint32_t size);
    ~PixelGridFont();

    PixelGridFont(const PixelGridFont&) = delete;
    PixelGridFont& operator=(const PixelGridFont&) = delete;

    lv_font_t* font() { return &font_; }

private:
    static bool glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* out,
                          std::uint32_t letter, std::uint32_t next);
    static const void* glyph_bitmap(lv_font_glyph_dsc_t* glyph, lv_draw_buf_t* scratch);

    lv_font_t* metrics_;
    lv_font_t font_{};
    std::uint32_t size_;
    std::array<lv_draw_buf_t*, 95> bitmaps_{};
};

} // namespace app
