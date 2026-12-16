// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "base_screen.h"
#include "fox_hunt_panel.h"
#include "selection_checkbox.h"
#include <array>
#include <memory>

namespace screen {
class WifiScanScreen : public BaseScreen {
public:
    WifiScanScreen(viewmodel::BaseViewModel& model, app::AssetManager& assets);
private:
    void build_content(lv_obj_t* content) override;
    void render();
    void render_handshake_dashboard();
    struct Row { lv_obj_t *box{}, *name{}, *metric{}, *detail{}; view::widgets::SelectionCheckbox checkbox{}; };
    struct HandshakeDashboard {
        lv_obj_t *root{}, *identity{}, *state_box{}, *state{};
        lv_obj_t *ap_meta{}, *ap_node{}, *route{}, *station_node{};
        std::array<lv_obj_t*, 4> message_nodes{};
        lv_obj_t *pmkid_box{}, *pmkid{};
        std::array<lv_obj_t*, 3> counter_boxes{};
        std::array<lv_obj_t*, 3> counters{};
        lv_obj_t *status{};
    } handshake_{};
    std::array<Row, 4> rows_{};
    std::unique_ptr<view::widgets::FoxHuntPanel> fox_panel_;
    lv_obj_t *title_{}, *channel_{}, *count_{}, *builder_{}, *message_{};
    size_t first_{};
    int last_mode_{-1};
};
}
