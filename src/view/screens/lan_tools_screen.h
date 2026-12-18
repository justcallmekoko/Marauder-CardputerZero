// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "base_screen.h"
#include "selection_checkbox.h"
#include <array>

namespace screen {
class LanToolsScreen : public BaseScreen {
public:
    LanToolsScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets);
private:
    void build_content(lv_obj_t* content) override;
    void render();
    struct Row {
        lv_obj_t *box{}, *name{}, *meta{};
        view::widgets::SelectionCheckbox checkbox{};
    };
    std::array<Row, 4> rows_{};
    lv_obj_t *title_{}, *link_{}, *summary_{}, *detail_{}, *progress_{};
};
} // namespace screen
