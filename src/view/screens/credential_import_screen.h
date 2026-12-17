// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "base_screen.h"
#include "selection_checkbox.h"
#include <array>

namespace screen {
class CredentialImportScreen : public BaseScreen {
public:
    CredentialImportScreen(viewmodel::BaseViewModel& model, app::AssetManager& assets);
private:
    struct Row { lv_obj_t *box{}, *name{}, *status{}; view::widgets::SelectionCheckbox checkbox{}; };
    void build_content(lv_obj_t* content) override;
    void render();
    lv_obj_t *title_{}, *message_{};
    std::array<Row, 3> rows_{};
    std::size_t first_{};
};
} // namespace screen
