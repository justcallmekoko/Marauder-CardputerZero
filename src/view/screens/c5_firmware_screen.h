// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "base_screen.h"

namespace screen {
class C5FirmwareScreen : public BaseScreen {
public:
    C5FirmwareScreen(viewmodel::BaseViewModel& model, app::AssetManager& assets);
private:
    void build_content(lv_obj_t* content) override;
    void render();
    lv_obj_t *title_{}, *target_{}, *release_{}, *port_{}, *mode_{}, *status_{}, *warning_{}, *bar_{};
};
}
