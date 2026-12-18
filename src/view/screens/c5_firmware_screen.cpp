// SPDX-License-Identifier: AGPL-3.0-only
#include "c5_firmware_screen.h"
#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"
#include <cstdlib>

namespace screen {
C5FirmwareScreen::C5FirmwareScreen(viewmodel::BaseViewModel& model, app::AssetManager& assets)
    : BaseScreen(model, assets) { init(); }
void C5FirmwareScreen::build_content(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    auto label = [&](int y, int size) {
        auto* item = lv_label_create(content);
        lv_obj_set_pos(item, 9, y);
        lv_obj_set_width(item, 302);
        auto* font = assets().load_standard_font(size);
        lv_obj_set_style_text_font(item, font ? font : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(item, colors.text, 0);
        lv_label_set_long_mode(item, LV_LABEL_LONG_CLIP);
        return item;
    };
    title_ = label(3, 13);
    target_ = label(22, 11);
    release_ = label(38, 10);
    port_ = label(53, 10);
    mode_ = label(68, 10);
    status_ = label(88, 10);
    warning_ = label(112, 9);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(status_, 23);
    lv_label_set_long_mode(warning_, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(warning_, 20);
    bar_ = lv_bar_create(content);
    lv_obj_set_pos(bar_, 9, 102);
    lv_obj_set_size(bar_, 302, 7);
    lv_bar_set_range(bar_, 0, 100);
    reactive::observe_obj(content, view_model().c5_subject(), [](lv_observer_t* observer, lv_subject_t*) {
        static_cast<C5FirmwareScreen*>(lv_observer_get_user_data(observer))->render();
    }, this);
}
void C5FirmwareScreen::render() {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto& vm = view_model();
    const auto& result = vm.c5_result();
    lv_label_set_text(title_, "C5 WARDRIVER  /  FIRMWARE");
    const std::string target = std::string("BOARD  ") + vm.c5_target();
    const std::string release = "SAVED  " + vm.c5_version() +
        "   LATEST  " + (result.latest.empty() ? "--" : result.latest);
    const std::string port = "USB  " + vm.c5_port();
    const std::string mode = std::string("INSTALL  ") +
        (vm.c5_full_install() ? "FULL / ERASES ALL" : "APP / KEEP SETTINGS");
    lv_label_set_text(target_, target.c_str());
    lv_label_set_text(release_, release.c_str());
    lv_label_set_text(port_, port.c_str());
    lv_label_set_text(mode_, mode.c_str());
    lv_obj_set_style_text_color(target_, colors.info, 0);
    lv_obj_set_style_text_color(release_, colors.text, 0);
    lv_obj_set_style_text_color(port_, colors.info, 0);
    lv_obj_set_style_text_color(mode_, vm.c5_full_install() ? colors.error : colors.info, 0);
    const auto progress = vm.c5_progress();
    if (vm.c5_busy() && vm.c5_progress_active() && !progress.empty()) {
        const int percent = std::atoi(progress.c_str());
        lv_bar_set_value(bar_, percent, LV_ANIM_OFF);
        lv_obj_remove_flag(bar_, LV_OBJ_FLAG_HIDDEN);
        const auto separator = progress.find(' ');
        const std::string status =
            (separator == std::string::npos ? progress + "%" :
             progress.substr(0, separator) + "% " + progress.substr(separator + 1));
        lv_label_set_long_mode(status_, LV_LABEL_LONG_CLIP);
        lv_obj_set_height(status_, 12);
        lv_label_set_text(status_, status.c_str());
    } else {
        lv_obj_add_flag(bar_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_long_mode(status_, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(status_, 23);
        lv_label_set_text(status_, result.message.c_str());
    }
    lv_obj_set_style_text_color(status_, result.state == "error" ? colors.error : colors.text, 0);
    const std::string warning = vm.c5_confirming() ?
        std::string(vm.c5_full_install() ? "ERASE + flash " : "Update app ") +
        vm.c5_version() + " to " + vm.c5_port() + "? Y / Esc" :
        vm.c5_full_install() ? "Full install deletes all C5 settings and logs." :
                               "App update needs a matching partition layout.";
    lv_label_set_text(warning_, warning.c_str());
    lv_obj_set_style_text_color(warning_, vm.c5_confirming() ? colors.error : colors.text_disabled, 0);
    set_key_guide(vm.c5_busy() ? "Working... keep C5 connected" :
        vm.c5_confirming() ? "Y Flash  Esc Cancel" :
        "T Board V Ver S Port M Mode D Save C Check R Scan Enter Review");
}
}
