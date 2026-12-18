// SPDX-License-Identifier: AGPL-3.0-only
#include "wardrive_stats_screen.h"

#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"

#include <algorithm>
#include <array>
#include <string>

namespace screen {
namespace {
std::string count_text(std::uint64_t value) {
    auto text = std::to_string(value);
    for (std::size_t i = text.size(); i > 3; i -= 3) text.insert(i - 3, ",");
    return text;
}
}

WardriveStatsScreen::WardriveStatsScreen(viewmodel::BaseViewModel& model, app::AssetManager& assets)
    : BaseScreen(model, assets) { init(); }

void WardriveStatsScreen::build_content(lv_obj_t* content) {
    const auto* small = assets().load_standard_font(10);
    const auto* number = assets().load_standard_font(14);
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        tabs_[i] = lv_obj_create(content);
        lv_obj_remove_style_all(tabs_[i]);
        lv_obj_set_pos(tabs_[i], i ? 162 : 6, 3);
        lv_obj_set_size(tabs_[i], 152, 21);
        lv_obj_set_style_bg_opa(tabs_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(tabs_[i], 1, 0);
        lv_obj_set_style_radius(tabs_[i], 4, 0);
        lv_obj_clear_flag(tabs_[i], LV_OBJ_FLAG_SCROLLABLE);
        tab_labels_[i] = lv_label_create(tabs_[i]);
        lv_label_set_text(tab_labels_[i], i ? "WDGWars" : "WiGLE");
        lv_obj_set_style_text_font(tab_labels_[i], small ? small : LV_FONT_DEFAULT, 0);
        lv_obj_center(tab_labels_[i]);
    }
    rank_ = lv_label_create(content);
    lv_obj_set_pos(rank_, 8, 28);
    lv_obj_set_width(rank_, 304);
    lv_label_set_long_mode(rank_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(rank_, small ? small : LV_FONT_DEFAULT, 0);
    for (std::size_t i = 0; i < cards_.size(); ++i) {
        cards_[i] = lv_obj_create(content);
        lv_obj_remove_style_all(cards_[i]);
        lv_obj_set_pos(cards_[i], 6 + static_cast<int>(i % 2) * 156,
                       43 + static_cast<int>(i / 2) * 35);
        lv_obj_set_size(cards_[i], 152, 32);
        lv_obj_set_style_bg_opa(cards_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cards_[i], 1, 0);
        lv_obj_set_style_radius(cards_[i], 4, 0);
        lv_obj_clear_flag(cards_[i], LV_OBJ_FLAG_SCROLLABLE);
        card_names_[i] = lv_label_create(cards_[i]);
        lv_obj_set_pos(card_names_[i], 7, 1);
        lv_obj_set_style_text_font(card_names_[i], small ? small : LV_FONT_DEFAULT, 0);
        card_values_[i] = lv_label_create(cards_[i]);
        lv_obj_set_pos(card_values_[i], 7, 13);
        lv_obj_set_width(card_values_[i], 138);
        lv_label_set_long_mode(card_values_[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(card_values_[i], number ? number : LV_FONT_DEFAULT, 0);
    }
    status_ = lv_label_create(content);
    lv_obj_set_pos(status_, 8, 112);
    lv_obj_set_width(status_, 304);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(status_, small ? small : LV_FONT_DEFAULT, 0);
    reactive::observe_obj(content, view_model().wardrive_stats_subject(),
        [](lv_observer_t* observer, lv_subject_t*) {
            static_cast<WardriveStatsScreen*>(lv_observer_get_user_data(observer))->render();
        }, this);
    render();
}

void WardriveStatsScreen::render() {
    const auto colors = view::palette(view_model().is_dark_mode());
    const bool wdg = view_model().wardrive_stats_wdg();
    const auto& stats = view_model().wardrive_account_stats();
    const auto accent = wdg ? lv_color_hex(0xd3ba96) : lv_color_hex(0x94c8c9);
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const bool selected = static_cast<bool>(i) == wdg;
        lv_obj_set_style_bg_color(tabs_[i], selected ? colors.button : colors.surface, 0);
        lv_obj_set_style_border_color(tabs_[i], selected ? accent : colors.border, 0);
        lv_obj_set_style_text_color(tab_labels_[i], selected ? accent : colors.text_disabled, 0);
    }
    const std::string rank = stats.ok ?
        "GLOBAL " + (stats.rank ? "#" + count_text(stats.rank) : std::string("--")) +
        (wdg ? "   MESH " + count_text(stats.extra2) :
        "   MONTH " + (stats.month_rank ? "#" + count_text(stats.month_rank) : std::string("--"))) :
        (view_model().wardrive_stats_busy() ? "Connecting to account..." : "Account stats unavailable");
    lv_label_set_text(rank_, rank.c_str());
    lv_obj_set_style_text_color(rank_, stats.ok ? accent : colors.text_disabled, 0);

    const std::array<const char*, 4> names = wdg ?
        std::array<const char*, 4>{"TOTAL", "WI-FI", "BLUETOOTH", "AIRCRAFT"} :
        std::array<const char*, 4>{"WI-FI DISCOVERED", "BT DISCOVERED", "WI-FI THIS MONTH", "LOCATIONS"};
    const std::array<std::uint64_t, 4> values = wdg ?
        std::array<std::uint64_t, 4>{stats.total, stats.wifi, stats.bluetooth, stats.extra1} :
        std::array<std::uint64_t, 4>{stats.wifi, stats.bluetooth, stats.extra2, stats.extra1};
    for (std::size_t i = 0; i < cards_.size(); ++i) {
        lv_obj_set_style_bg_color(cards_[i], colors.button, 0);
        lv_obj_set_style_border_color(cards_[i], colors.border, 0);
        lv_label_set_text(card_names_[i], names[i]);
        const auto value = stats.ok ? count_text(values[i]) : std::string("--");
        lv_label_set_text(card_values_[i], value.c_str());
        lv_obj_set_style_text_color(card_names_[i], i == 0 ? accent : colors.text_disabled, 0);
        lv_obj_set_style_text_color(card_values_[i], i == 0 ? accent : colors.text, 0);
    }
    const auto status = view_model().wardrive_stats_busy() ? "Refreshing both accounts..." :
        stats.ok ? "Account totals are current" :
        stats.message.empty() ? "Set credentials in Device > Accounts" : stats.message;
    lv_label_set_text(status_, status.c_str());
    lv_obj_set_style_text_color(status_, view_model().wardrive_stats_busy() ? colors.warning :
        stats.ok ? colors.success : colors.error, 0);
    set_key_guide("Z/C Service   R Refresh   Esc Back");
}
} // namespace screen
