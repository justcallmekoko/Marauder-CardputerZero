// SPDX-License-Identifier: AGPL-3.0-only
#include "bluetooth_attack_screen.h"
#include "asset_manager.h"
#include "theme.h"

namespace screen {
BluetoothAttackScreen::BluetoothAttackScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets)
    : BaseScreen(vm, assets) { init(); }
BluetoothAttackScreen::~BluetoothAttackScreen() { if (timer_) lv_timer_delete(timer_); }

void BluetoothAttackScreen::build_content(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto label = [&](int x, int y, int width, int size) {
        auto* object = lv_label_create(content);
        lv_obj_set_pos(object, x, y);
        lv_obj_set_width(object, width);
        lv_label_set_long_mode(object, LV_LABEL_LONG_CLIP);
        auto* font = assets().load_standard_font(size);
        lv_obj_set_style_text_font(object, font ? font : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(object, colors.text, 0);
        return object;
    };
    profile_ = label(9, 4, 302, 18);
    adapter_ = label(9, 29, 302, 11);
    limits_ = label(9, 48, 302, 11);
    warning_ = label(9, 70, 302, 11);
    lv_obj_set_style_text_color(warning_, colors.warning, 0);
    lv_label_set_text(warning_, "TRANSMITS BLE. Authorized isolated testing only.");
    state_ = label(9, 99, 100, 14);
    status_ = label(106, 101, 205, 11);
    lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_RIGHT, 0);
    name_ = label(9, 126, 302, 11);
    timer_ = lv_timer_create([](lv_timer_t* timer) {
        static_cast<BluetoothAttackScreen*>(lv_timer_get_user_data(timer))->sample();
    }, 100, this);
    sample();
}

void BluetoothAttackScreen::sample() {
    const auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    using State = viewmodel::BaseViewModel::BluetoothAttackState;
    const auto state = vm.bluetooth_attack_state();
    lv_label_set_text(profile_, vm.bluetooth_attack_profile().c_str());
    lv_label_set_text(limits_, vm.bluetooth_attack_limits().c_str());
    const char* label = state == State::Review ? "REVIEW" : state == State::Armed ? "ARMED" :
                        state == State::Starting ? "STARTING" : state == State::Running ? "ACTIVE" :
                        state == State::Stopping ? "STOPPING" :
                        state == State::Finished ? "FINISHED" : "ERROR";
    lv_label_set_text(state_, label);
    lv_obj_set_style_text_color(state_, state == State::Running ? colors.warning :
        state == State::Finished ? colors.success : state == State::Error ? colors.error : colors.info, 0);
    lv_label_set_text(adapter_, vm.screen_field(vm.bluetooth_attack_adapter()).c_str());
    lv_label_set_text(status_, vm.screen_field(vm.bluetooth_attack_status()).c_str());
    const auto& name = vm.bluetooth_attack_name();
    if (vm.bluetooth_attack_raw_hci())
        lv_label_set_text(name_, vm.screen_field(name).c_str());
    else
        lv_label_set_text(name_, name.empty() ? "No advertisement registered" :
            ("Display name: " + vm.screen_field(name)).c_str());
    if (state == State::Review) set_key_guide("Enter Arm  Esc Back");
    else if (state == State::Armed) set_key_guide("Enter Start  Esc Cancel");
    else if (state == State::Starting || state == State::Running) set_key_guide("Enter Stop  Esc Stop/Back");
    else if (state == State::Stopping) set_key_guide("Esc Back");
    else set_key_guide("Enter Review  Esc Back");
}
}
