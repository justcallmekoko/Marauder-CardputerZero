/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "asset_manager.h"

#include "logger.h"

#if LV_USE_FREETYPE
#include "src/libs/freetype/lv_freetype.h"
#endif

#include <algorithm>
#include <utility>

// Native one-bit cuts of the handheld face. Keep every requested UI size at
// its own metrics; using a 10 px cut for a 14 px label changes the layout.
extern "C" {
LV_FONT_DECLARE(marauder_handheld_8)
LV_FONT_DECLARE(marauder_handheld_9)
LV_FONT_DECLARE(marauder_handheld_10)
LV_FONT_DECLARE(marauder_handheld_11)
LV_FONT_DECLARE(marauder_handheld_12)
LV_FONT_DECLARE(marauder_handheld_13)
LV_FONT_DECLARE(marauder_handheld_14)
LV_FONT_DECLARE(marauder_handheld_15)
LV_FONT_DECLARE(marauder_handheld_16)
LV_FONT_DECLARE(marauder_handheld_17)
LV_FONT_DECLARE(marauder_handheld_18)
LV_FONT_DECLARE(marauder_handheld_19)
LV_FONT_DECLARE(marauder_handheld_20)
LV_FONT_DECLARE(marauder_handheld_21)
LV_FONT_DECLARE(marauder_handheld_22)
LV_FONT_DECLARE(marauder_handheld_23)
LV_FONT_DECLARE(marauder_handheld_24)
}

#ifndef APP_NAME
#define APP_NAME "marauder_cardputerzero"
#endif

#ifndef APP_CMAKE_ASSETS_ROOT
#define APP_CMAKE_ASSETS_ROOT ""
#endif

#ifndef APP_SOURCE_ASSETS_ROOT
#define APP_SOURCE_ASSETS_ROOT "assets"
#endif

namespace app {
namespace {

#if !USE_DESKTOP
constexpr const char* kNotoSansCjkRegular =
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
constexpr const char* kNotoSansCjkBold =
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc";
#endif

bool path_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

std::filesystem::path weakly_canonical_path(const std::filesystem::path& path) {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(path, ec);
    return ec ? path.lexically_normal() : canonical;
}

#if !USE_DESKTOP
const lv_font_t* fallback_font(uint32_t size) {
    if (size <= 10) {
        return &lv_font_montserrat_10;
    }
    if (size <= 12) {
        return &lv_font_montserrat_12;
    }
    if (size <= 14) {
        return &lv_font_montserrat_14;
    }
    if (size <= 16) {
        return &lv_font_montserrat_16;
    }
    if (size <= 18) {
        return &lv_font_montserrat_18;
    }
    if (size <= 20) {
        return &lv_font_montserrat_20;
    }
    if (size <= 24) {
        return &lv_font_montserrat_24;
    }
    return &lv_font_montserrat_28;
}
#endif

const lv_font_t* handheld_bitmap_font(uint32_t size) {
    switch (size) {
        case 8: return &marauder_handheld_8;
        case 9: return &marauder_handheld_9;
        case 10: return &marauder_handheld_10;
        case 11: return &marauder_handheld_11;
        case 12: return &marauder_handheld_12;
        case 13: return &marauder_handheld_13;
        case 14: return &marauder_handheld_14;
        case 15: return &marauder_handheld_15;
        case 16: return &marauder_handheld_16;
        case 17: return &marauder_handheld_17;
        case 18: return &marauder_handheld_18;
        case 19: return &marauder_handheld_19;
        case 20: return &marauder_handheld_20;
        case 21: return &marauder_handheld_21;
        case 22: return &marauder_handheld_22;
        case 23: return &marauder_handheld_23;
        case 24: return &marauder_handheld_24;
        default: return nullptr;
    }
}

} // namespace

struct AssetManager::LoadedFont {
    std::filesystem::path path;
    uint32_t size;
    lv_font_t* font;
};

struct AssetManager::StandardFont {
    uint32_t size;
    StandardFontWeight weight;
    lv_font_t font;
};

AssetManager::AssetManager(std::string app_name, std::filesystem::path cmake_assets_root) {
    add_root_if_valid(std::move(cmake_assets_root));
    add_root_if_valid(default_cmake_assets_root());
    add_root_if_valid(APP_SOURCE_ASSETS_ROOT);
    add_root_if_valid(std::filesystem::path{"/usr/share"} / app_name);
}

AssetManager::~AssetManager() {
#if LV_USE_FREETYPE
    for (auto& loaded_font : loaded_fonts_) {
        if (loaded_font && loaded_font->font) {
            lv_freetype_font_delete(loaded_font->font);
        }
    }

#endif
}

std::string AssetManager::default_app_name() {
    return APP_NAME;
}

std::filesystem::path AssetManager::default_cmake_assets_root() {
    return APP_CMAKE_ASSETS_ROOT;
}

const std::vector<std::filesystem::path>& AssetManager::roots() const {
    return roots_;
}

std::filesystem::path AssetManager::resolve(const std::filesystem::path& relative_path) const {
    if (relative_path.is_absolute() && path_exists(relative_path)) {
        return weakly_canonical_path(relative_path);
    }

    for (const auto& root : roots_) {
        auto candidate = root / relative_path;
        if (path_exists(candidate)) {
            return weakly_canonical_path(candidate);
        }
    }

    return {};
}

std::filesystem::path AssetManager::resolve_font(const std::filesystem::path& file_name) const {
    return resolve(std::filesystem::path{"fonts"} / file_name);
}

lv_font_t* AssetManager::load_font(const std::filesystem::path& file_name, uint32_t size) {
#if LV_USE_FREETYPE
    auto path = resolve_font(file_name);
    if (path.empty()) {
        LOG_WARN("font asset not found: {}", file_name.string());
        return nullptr;
    }

    auto existing = std::find_if(loaded_fonts_.begin(), loaded_fonts_.end(), [&](const auto& loaded_font) {
        return loaded_font && loaded_font->path == path && loaded_font->size == size;
    });
    if (existing != loaded_fonts_.end()) {
        return (*existing)->font;
    }

    lv_font_t* font = lv_freetype_font_create(path.string().c_str(),
                                              LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                              size,
                                              LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!font) {
        LOG_WARN("failed to load freetype font: {}", path.string());
        return nullptr;
    }

    loaded_fonts_.push_back(std::make_unique<LoadedFont>(LoadedFont{path, size, font}));
    LOG_INFO("loaded freetype font: {} ({})", path.string(), size);
    return font;
#else
    LV_UNUSED(file_name);
    LV_UNUSED(size);
    LOG_WARN("FreeType font loading requested but LV_USE_FREETYPE is disabled");
    return nullptr;
#endif
}

lv_font_t* AssetManager::load_standard_font(uint32_t size, StandardFontWeight weight) {
    if (const auto* bitmap = handheld_bitmap_font(size)) {
        const auto existing = std::find_if(standard_fonts_.begin(), standard_fonts_.end(),
            [&](const auto& item) { return item->size == size && item->weight == weight; });
        if (existing != standard_fonts_.end()) return &(*existing)->font;

        auto standard = std::make_unique<StandardFont>(StandardFont{size, weight, *bitmap});
#if USE_DESKTOP
        standard->font.fallback = &lv_font_montserrat_12;
#else
        const char* path = weight == StandardFontWeight::Regular
                               ? kNotoSansCjkRegular : kNotoSansCjkBold;
        auto* fallback = load_font(path, size);
        if (fallback) fallback->fallback = fallback_font(size);
        standard->font.fallback = fallback ? fallback : fallback_font(size);
#endif
        auto* result = &standard->font;
        standard_fonts_.push_back(std::move(standard));
        return result;
    }

    auto* pixel = load_font("Marauder-Handheld.ttf", size);
#if USE_DESKTOP
    if (pixel) pixel->fallback = &lv_font_montserrat_12;
    LV_UNUSED(size);
    LV_UNUSED(weight);
    return pixel;
#else
    const char* path = weight == StandardFontWeight::Regular
                           ? kNotoSansCjkRegular
                           : kNotoSansCjkBold;
    auto* font = load_font(path, size);
    if (font) {
        font->fallback = fallback_font(size);
    }
    if (pixel) pixel->fallback = font ? font : fallback_font(size);
    return pixel ? pixel : font;
#endif
}

void AssetManager::add_root_if_valid(std::filesystem::path path) {
    if (path.empty()) {
        return;
    }

    path = weakly_canonical_path(path);
    if (!path_exists(path)) {
        return;
    }

    auto it = std::find(roots_.begin(), roots_.end(), path);
    if (it == roots_.end()) {
        roots_.push_back(std::move(path));
    }
}

} // namespace app
