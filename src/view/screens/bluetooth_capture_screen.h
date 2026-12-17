// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "base_screen.h"
#include "fox_hunt_panel.h"
#include "selection_checkbox.h"
#include <array>
#include <memory>

namespace screen {
class BluetoothCaptureScreen : public BaseScreen {
public:
    BluetoothCaptureScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets);
private:
    void build_content(lv_obj_t* content) override;
    void render();
    struct Row { lv_obj_t *box{}, *name{}, *meta{}, *data{}; view::widgets::SelectionCheckbox checkbox{}; };
    struct SoundStageRow { lv_obj_t *box{}, *node{}, *number{}, *label{}, *state{}; };
    std::array<Row, 4> rows_{};
    lv_obj_t *title_{}, *counts_{}, *status_{}, *detail_{};
    lv_obj_t *sound_panel_{}, *sound_identity_{}, *sound_meta_{},
             *sound_badge_{}, *sound_badge_text_{}, *sound_status_{};
    std::array<SoundStageRow, 3> sound_stages_{};
    std::unique_ptr<view::widgets::FoxHuntPanel> fox_panel_;
};
} // namespace screen
