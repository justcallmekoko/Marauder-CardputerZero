// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "base_screen.h"

#include <array>
#include <memory>
#include <string>

namespace screen {

// Keyboard-driven fake Remote ID broadcast page: orbiting fleet map on the
// left, toolbar rows on the right (F/X browse, Enter runs, Z/D zoom).
class RidBroadcastScreen : public BaseScreen {
public:
    RidBroadcastScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~RidBroadcastScreen() override;

protected:
    void build_content(lv_obj_t* content) override;

private:
    struct Row { lv_obj_t* box = nullptr; lv_obj_t* name = nullptr; lv_obj_t* meta = nullptr; };
    void render();

    lv_obj_t* title_ = nullptr;
    lv_obj_t* count_ = nullptr;
    lv_obj_t* map_ = nullptr;
    lv_obj_t* range_ = nullptr;
    lv_obj_t* credit_ = nullptr;
    lv_obj_t* hint_ = nullptr;
    lv_obj_t* message_ = nullptr;
    std::array<lv_obj_t*, 4> tiles_{};
    std::array<std::string, 4> tile_paths_{};
    std::array<lv_obj_t*, 2> rings_{};
    lv_obj_t* you_ = nullptr;
    std::array<lv_obj_t*, 8> markers_{};
    std::array<lv_obj_t*, 8> centers_{};
    lv_obj_t* cross_x_ = nullptr;
    lv_obj_t* cross_y_ = nullptr;
    lv_obj_t* cross_dot_ = nullptr;
    std::array<lv_point_precise_t, 2> cross_h_pts_{};
    std::array<lv_point_precise_t, 2> cross_v_pts_{};
    std::array<Row, 5> rows_{};
    lv_timer_t* timer_ = nullptr;
};

}  // namespace screen
