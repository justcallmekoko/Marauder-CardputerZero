// SPDX-License-Identifier: AGPL-3.0-only
#include "bluetooth_attack_screen.h"
#include "asset_manager.h"
#include "theme.h"

namespace screen {
BluetoothAttackScreen::BluetoothAttackScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets)
    : BaseScreen(vm, assets) { init(); }
BluetoothAttackScreen::~BluetoothAttackScreen() { if (timer_) lv_timer_delete(timer_); }

void BluetoothAttackScreen::build_content(lv_obj_t* content) {
    if (view_model().bluetooth_attack_raw_hci()) {
        build_apple_juice(content);
    } else {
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
    }
    timer_ = lv_timer_create([](lv_timer_t* timer) {
        static_cast<BluetoothAttackScreen*>(lv_timer_get_user_data(timer))->sample();
    }, 100, this);
    sample();
}

void BluetoothAttackScreen::build_apple_juice(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto label = [&](int x, int y, int width, const lv_font_t* font, lv_color_t color) {
        auto* object = lv_label_create(content);
        lv_obj_set_pos(object, x, y);
        lv_obj_set_width(object, width);
        lv_label_set_long_mode(object, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_font(object, font, 0);
        lv_obj_set_style_text_color(object, color, 0);
        return object;
    };
    auto* title_font = assets().load_standard_font(20);
    profile_ = label(10, 2, 202, title_font ? title_font : &lv_font_montserrat_20, colors.text);
    lv_label_set_text(profile_, "Apple Juice");
    state_ = label(229, 8, 80, &lv_font_montserrat_10, colors.info);
    lv_obj_set_style_text_align(state_, LV_TEXT_ALIGN_RIGHT, 0);
    phase_dot_ = lv_obj_create(content);
    lv_obj_remove_style_all(phase_dot_);
    lv_obj_set_pos(phase_dot_, 217, 11);
    lv_obj_set_size(phase_dot_, 5, 5);
    lv_obj_set_style_radius(phase_dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(phase_dot_, LV_OPA_COVER, 0);
    adapter_ = label(10, 29, 230, &lv_font_montserrat_10, colors.text_disabled);
    auto* transmit = label(254, 29, 56, &lv_font_montserrat_10, colors.warning);
    lv_obj_set_style_text_align(transmit, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(transmit, "BLE TX");
    auto* rule = lv_obj_create(content);
    lv_obj_remove_style_all(rule);
    lv_obj_set_pos(rule, 10, 45);
    lv_obj_set_size(rule, 300, 1);
    lv_obj_set_style_bg_color(rule, colors.border, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    rotation_ = label(10, 50, 62, &lv_font_montserrat_28, colors.text);
    rotation_total_ = label(72, 67, 98, &lv_font_montserrat_10, colors.text_disabled);
    auto* kind_heading = label(177, 53, 133, &lv_font_montserrat_10, colors.text_disabled);
    lv_label_set_text(kind_heading, "CURRENT PAYLOAD");
    payload_type_ = label(177, 68, 133, &lv_font_montserrat_14, colors.info);
    address_ = label(10, 84, 300, &lv_font_montserrat_10, colors.text_disabled);
    progress_ = lv_bar_create(content);
    lv_obj_set_pos(progress_, 10, 96);
    lv_obj_set_size(progress_, 300, 4);
    lv_bar_set_range(progress_, 0, 30);
    lv_obj_set_style_radius(progress_, 2, 0);
    lv_obj_set_style_bg_color(progress_, colors.button, 0);
    lv_obj_set_style_bg_opa(progress_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(progress_, colors.info, LV_PART_INDICATOR);
    lv_obj_set_style_radius(progress_, 2, LV_PART_INDICATOR);
    status_ = label(10, 102, 300, &lv_font_montserrat_10, colors.text);
    lv_obj_set_height(status_, 22);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_WRAP);
}

void BluetoothAttackScreen::sample() {
    const auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    using State = viewmodel::BaseViewModel::BluetoothAttackState;
    const auto state = vm.bluetooth_attack_state();
    if (vm.bluetooth_attack_raw_hci()) {
        const char* phase = state == State::Review ? "REVIEW" : state == State::Armed ? "ARMED" :
                            state == State::Starting ? "CLAIMING" : state == State::Running ? "ON AIR" :
                            state == State::Stopping ? "RESTORING" :
                            state == State::Finished ? "FINISHED" : "ERROR";
        const auto accent = state == State::Running ? colors.warning :
                            state == State::Finished ? colors.success :
                            state == State::Error ? colors.error : colors.info;
        lv_label_set_text(state_, phase);
        lv_obj_set_style_text_color(state_, accent, 0);
        lv_obj_set_style_bg_color(phase_dot_, accent, 0);
        lv_label_set_text(adapter_, vm.screen_field(vm.bluetooth_attack_adapter()).c_str());
        lv_label_set_text_fmt(rotation_, "%02u", vm.bluetooth_attack_rotation());
        lv_label_set_text_fmt(rotation_total_, "/ %u rotations", vm.bluetooth_attack_rotation_total());
        lv_bar_set_value(progress_, static_cast<int32_t>(vm.bluetooth_attack_rotation()), LV_ANIM_OFF);
        lv_obj_set_style_bg_color(progress_, accent, LV_PART_INDICATOR);
        lv_label_set_text(payload_type_, vm.bluetooth_attack_payload_type().empty() ?
            "Waiting" : vm.bluetooth_attack_payload_type().c_str());
        lv_label_set_text(address_, vm.bluetooth_attack_address().empty() ?
            "Temporary address pending" :
            ("Temporary address  " + vm.screen_field(vm.bluetooth_attack_address())).c_str());
        const char* message = state == State::Running ? "Broadcasting; Enter or Esc stops" :
                              state == State::Stopping ? "Transmission stopped; restoring controller" :
                              state == State::Finished ? "Controller restored; no transmission active" :
                              vm.bluetooth_attack_status().c_str();
        lv_label_set_text(status_, vm.screen_field(message).c_str());
        if (state == State::Review) set_key_guide("Enter Arm  Esc Back");
        else if (state == State::Armed) set_key_guide("Enter Start  Esc Cancel");
        else if (state == State::Starting || state == State::Running)
            set_key_guide("Enter Stop  Esc Stop/Back");
        else if (state == State::Stopping) set_key_guide("Esc Back");
        else set_key_guide("Enter Review  Esc Back");
        return;
    }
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
