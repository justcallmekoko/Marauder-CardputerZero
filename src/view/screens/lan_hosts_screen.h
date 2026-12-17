// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "base_screen.h"
#include "selection_checkbox.h"
#include <array>

namespace screen {
class LanHostsScreen : public BaseScreen {
public:
    LanHostsScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets);
private:
    void build_content(lv_obj_t* content) override;
    void render();
    struct Row { lv_obj_t *box{}, *name{}, *meta{}; view::widgets::SelectionCheckbox checkbox{}; };
    std::array<Row, 4> rows_{};
    lv_obj_t *title_{}, *count_{}, *status_{}, *details_{}, *progress_{};
    lv_obj_t *fp_heading_{}, *fp_name_{}, *fp_confidence_{}, *fp_bar_{};
};
} // namespace screen
