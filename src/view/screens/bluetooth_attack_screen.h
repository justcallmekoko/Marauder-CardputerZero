// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "base_screen.h"

namespace screen {
class BluetoothAttackScreen : public BaseScreen {
public:
    BluetoothAttackScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets);
    ~BluetoothAttackScreen() override;
private:
    void build_content(lv_obj_t* content) override;
    void build_apple_juice(lv_obj_t* content);
    void sample();
    lv_obj_t *profile_{}, *adapter_{}, *limits_{}, *warning_{}, *state_{}, *status_{}, *name_{};
    lv_obj_t *rotation_{}, *rotation_total_{}, *payload_type_{}, *address_{}, *progress_{}, *phase_dot_{};
    lv_timer_t* timer_{};
};
}
