// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "base_screen.h"
#include <array>

namespace screen {
class WardriveStatsScreen : public BaseScreen {
public:
    WardriveStatsScreen(viewmodel::BaseViewModel& model, app::AssetManager& assets);
private:
    void build_content(lv_obj_t* content) override;
    void render();
    std::array<lv_obj_t*, 2> tabs_{};
    std::array<lv_obj_t*, 2> tab_labels_{};
    std::array<lv_obj_t*, 4> cards_{}, card_names_{}, card_values_{};
    lv_obj_t *rank_{}, *status_{};
};
} // namespace screen
