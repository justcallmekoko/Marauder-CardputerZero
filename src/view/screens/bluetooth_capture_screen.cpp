// SPDX-License-Identifier: AGPL-3.0-only
#include "bluetooth_capture_screen.h"
#include "asset_manager.h"
#include "bindings.h"
#include "find_my_sound_layout.h"
#include "find_my_sound_presentation.h"
#include "theme.h"
#include <algorithm>
#include <string>

namespace screen {
namespace {
lv_color_t accent(const platform::ble::Classification& item, const view::ThemePalette& colors) {
    using platform::ble::Kind;
    if (item.matches & platform::ble::bit(Kind::FindMy)) return colors.success;
    if (item.matches & platform::ble::bit(Kind::IBeacon)) return colors.info;
    if (item.matches & platform::ble::bit(Kind::Flipper)) return colors.primary;
    if (item.matches & platform::ble::bit(Kind::Flock)) return colors.warning;
    if (item.matches & platform::ble::bit(Kind::Meta)) return lv_color_hex(0xAD9CC9);
    if (item.matches & platform::ble::bit(Kind::SerialModule)) return colors.error;
    return colors.text_disabled;
}
}
BluetoothCaptureScreen::BluetoothCaptureScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets)
    : BaseScreen(vm, assets) { init(); }

void BluetoothCaptureScreen::build_content(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto label = [&](lv_obj_t* parent, int x, int y, int width, int size) {
        auto* object = lv_label_create(parent);
        lv_obj_set_pos(object, x, y);
        lv_obj_set_width(object, width);
        lv_label_set_long_mode(object, LV_LABEL_LONG_CLIP);
        auto* font = assets().load_standard_font(size);
        lv_obj_set_style_text_font(object, font ? font : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(object, colors.text, 0);
        return object;
    };
    title_ = label(content, 8, 1, 185, 14);
    counts_ = label(content, 189, 3, 123, 10);
    lv_obj_set_style_text_align(counts_, LV_TEXT_ALIGN_RIGHT, 0);
    status_ = label(content, 8, 19, 304, 10);
    detail_ = label(content, 8, 31, 304, 11);
    lv_label_set_long_mode(detail_, LV_LABEL_LONG_WRAP);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        row.box = lv_obj_create(content);
        lv_obj_remove_style_all(row.box);
        lv_obj_set_pos(row.box, 6, 28 + static_cast<int>(i) * 23);
        lv_obj_set_size(row.box, 308, 22);
        lv_obj_set_style_radius(row.box, 4, 0);
        lv_obj_set_style_bg_opa(row.box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row.box, 1, 0);
        lv_obj_clear_flag(row.box, LV_OBJ_FLAG_SCROLLABLE);
        row.name = label(row.box, 6, 0, 187, 11);
        row.checkbox = view::widgets::create_selection_checkbox(row.box, 6, 4);
        row.meta = label(row.box, 195, 2, 105, 9);
        lv_obj_set_style_text_align(row.meta, LV_TEXT_ALIGN_RIGHT, 0);
        row.data = label(row.box, 6, 12, 294, 9);
    }

    namespace layout = view::find_my_sound_layout;
    const auto place = [](lv_obj_t* object, layout::Rect rect) {
        lv_obj_set_pos(object, rect.x, rect.y);
        lv_obj_set_size(object, rect.width, rect.height);
    };
    sound_panel_ = lv_obj_create(content);
    lv_obj_remove_style_all(sound_panel_);
    place(sound_panel_, layout::kViewport);
    lv_obj_set_style_bg_color(sound_panel_, colors.surface, 0);
    lv_obj_set_style_bg_opa(sound_panel_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(sound_panel_, LV_OBJ_FLAG_SCROLLABLE);

    sound_identity_ = label(sound_panel_, layout::kIdentity.x, layout::kIdentity.y,
                            layout::kIdentity.width, 16);
    place(sound_identity_, layout::kIdentity);
    lv_label_set_long_mode(sound_identity_, LV_LABEL_LONG_MODE_DOTS);
    sound_meta_ = label(sound_panel_, layout::kTargetMeta.x, layout::kTargetMeta.y,
                        layout::kTargetMeta.width, 9);
    place(sound_meta_, layout::kTargetMeta);
    lv_label_set_long_mode(sound_meta_, LV_LABEL_LONG_MODE_DOTS);

    sound_badge_ = lv_obj_create(sound_panel_);
    lv_obj_remove_style_all(sound_badge_);
    place(sound_badge_, layout::kOverallBadge);
    lv_obj_set_style_radius(sound_badge_, 5, 0);
    lv_obj_set_style_border_width(sound_badge_, 1, 0);
    lv_obj_clear_flag(sound_badge_, LV_OBJ_FLAG_SCROLLABLE);
    sound_badge_text_ = label(sound_badge_, 3, 2, layout::kOverallBadge.width - 6, 10);
    lv_obj_set_height(sound_badge_text_, layout::kOverallBadge.height - 4);
    lv_obj_set_style_text_align(sound_badge_text_, LV_TEXT_ALIGN_CENTER, 0);

    static constexpr const char* stage_labels[] = {"CONNECT", "FIND SERVICE", "SEND COMMAND"};
    for (std::size_t i = 0; i < sound_stages_.size(); ++i) {
        auto& row = sound_stages_[i];
        row.box = lv_obj_create(sound_panel_);
        lv_obj_remove_style_all(row.box);
        place(row.box, layout::kStageRows[i]);
        lv_obj_set_style_radius(row.box, 4, 0);
        lv_obj_set_style_border_width(row.box, 1, 0);
        lv_obj_clear_flag(row.box, LV_OBJ_FLAG_SCROLLABLE);

        row.node = lv_obj_create(row.box);
        lv_obj_remove_style_all(row.node);
        place(row.node, layout::kStageNode);
        lv_obj_set_style_radius(row.node, 7, 0);
        lv_obj_set_style_border_width(row.node, 1, 0);
        lv_obj_clear_flag(row.node, LV_OBJ_FLAG_SCROLLABLE);
        row.number = label(row.node, 0, 0, layout::kStageNode.width, 9);
        lv_obj_set_height(row.number, layout::kStageNode.height);
        lv_obj_set_style_text_align(row.number, LV_TEXT_ALIGN_CENTER, 0);
        const std::string number = std::to_string(i + 1);
        lv_label_set_text(row.number, number.c_str());

        row.label = label(row.box, layout::kStageLabel.x, layout::kStageLabel.y,
                          layout::kStageLabel.width, 10);
        lv_obj_set_height(row.label, layout::kStageLabel.height);
        lv_label_set_text(row.label, stage_labels[i]);
        row.state = label(row.box, layout::kStageState.x, layout::kStageState.y,
                          layout::kStageState.width, 9);
        lv_obj_set_height(row.state, layout::kStageState.height);
        lv_obj_set_style_text_align(row.state, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(row.state, LV_LABEL_LONG_MODE_DOTS);
    }

    sound_status_ = label(sound_panel_, layout::kStatus.x, layout::kStatus.y,
                          layout::kStatus.width, 9);
    place(sound_status_, layout::kStatus);
    lv_label_set_long_mode(sound_status_, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_pad_left(sound_status_, 5, 0);
    lv_obj_set_style_pad_right(sound_status_, 5, 0);
    lv_obj_set_style_pad_top(sound_status_, 2, 0);
    lv_obj_set_style_radius(sound_status_, 4, 0);
    lv_obj_set_style_bg_opa(sound_status_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(sound_status_, 1, 0);
    lv_obj_add_flag(sound_panel_, LV_OBJ_FLAG_HIDDEN);

    fox_panel_ = std::make_unique<view::widgets::FoxHuntPanel>(content, assets());
    reactive::observe_obj(content, view_model().bluetooth_subject(), [](lv_observer_t* observer, lv_subject_t*) {
        static_cast<BluetoothCaptureScreen*>(lv_observer_get_user_data(observer))->render();
    }, this);
}

void BluetoothCaptureScreen::render() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    const auto view = vm.bluetooth_view();
    const bool feed = view == 0, filters = view == 1, devices = view == 2,
               actions = view == 3, info = view == 4, fox = view == 5, sound = view == 6;
    if (sound) lv_obj_remove_flag(sound_panel_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(sound_panel_, LV_OBJ_FLAG_HIDDEN);
    for (auto* object : {title_, counts_}) {
        if (sound) lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
    }
    const auto visible = vm.bluetooth_visible_indices();
    const auto& records = vm.bluetooth_devices();
    const auto& sightings = vm.bluetooth_feed();
    const auto* selected = vm.bluetooth_selected();
    const std::string title = feed ? "Bluetooth / advertisements" : filters ? "Bluetooth / filters" :
        devices ? "Bluetooth / devices" : actions ? "Device operations" :
        info ? "Device information" : fox ? "Fox hunt" : "Find My / play sound";
    lv_label_set_text(title_, title.c_str());
    const std::string count = vm.bluetooth_evidence_active() ?
        "REC " + std::to_string(vm.bluetooth_evidence_count()) : devices ? std::to_string(visible.size()) + "/" +
        std::to_string(records.size()) + (vm.bluetooth_list_full() ? " FULL" : "") :
        std::to_string(vm.bluetooth_total()) + " reports  " +
        std::to_string(visible.size()) + " devices";
    lv_label_set_text(counts_, count.c_str());
    lv_obj_set_style_text_color(counts_, vm.bluetooth_evidence_active() ? colors.error : colors.info, 0);
    const auto state = vm.bluetooth_running() ? "LIVE" : vm.bluetooth_starting() ? "STARTING" : "PAUSED";
    const auto filter = vm.bluetooth_filter() ? "FILTER" : "ALL";
    const auto sound_state = vm.bluetooth_sound_state();
    const std::string status = devices ? vm.bluetooth_search_editing() ?
        "FIND> " + vm.screen_name(vm.bluetooth_search()) + "_  Enter Apply  Esc Cancel" :
        std::string(state) + " " + vm.bluetooth_adapter_name() +
        (vm.bluetooth_evidence_active() ? "  REC" : "") +
        (vm.bluetooth_builder() ? " BUILD" : " B OFF") + "  SORT " +
        model::recon_sort_label(vm.bluetooth_sort()) +
        (vm.bluetooth_search().empty() ? "" : "  FIND " + vm.screen_name(vm.bluetooth_search())) :
        std::string(state) + "  " + vm.bluetooth_adapter_name() + "  " + filter +
        (vm.bluetooth_evidence_active() ? "  REC" : "") + "  " +
        (vm.bluetooth_builder() ? "BUILD ON" : "BUILD OFF") + "  " + vm.bluetooth_status();
    lv_label_set_text(status_, status.c_str());
    const auto status_color = vm.bluetooth_running() ? colors.success : colors.warning;
    lv_obj_set_style_text_color(status_, status_color, 0);
    if (fox || sound) lv_obj_add_flag(status_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(status_, LV_OBJ_FLAG_HIDDEN);
    fox_panel_->show(fox);
    if (fox && selected) {
        fox_panel_->render(vm.bluetooth_fox(), vm.screen_name(selected->observation.name.empty() ?
            selected->classification.type : selected->observation.name), selected->classification.vendor,
            accent(selected->classification, colors), vm.is_dark_mode(), vm.bluetooth_running(),
            vm.censor_enabled(), true, vm.bluetooth_status());
    }
    if (sound) {
        using SoundState = viewmodel::BaseViewModel::BluetoothSoundState;
        using Lifecycle = view::find_my_sound::Lifecycle;
        using StageState = view::find_my_sound::StageState;
        const auto stage = vm.bluetooth_sound_stage();
        const auto lifecycle = sound_state == SoundState::Review ? Lifecycle::Review :
            sound_state == SoundState::Starting ? Lifecycle::Starting :
            sound_state == SoundState::Finished ? Lifecycle::Finished :
            sound_state == SoundState::Uncertain ? Lifecycle::Uncertain :
            sound_state == SoundState::Cleanup ? Lifecycle::Cleanup : Lifecycle::Error;
        const auto presentation = view::find_my_sound::present(lifecycle, stage);
        const auto overall_color = presentation.tone == view::find_my_sound::Tone::Success ? colors.success :
            presentation.tone == view::find_my_sound::Tone::Error ? colors.error :
            presentation.tone == view::find_my_sound::Tone::Info ? colors.info : colors.warning;

        const std::string identity = selected ? vm.screen_name(
            selected->observation.name.empty() ? selected->classification.type :
            selected->observation.name) : "Find My tracker";
        const std::string target_meta = selected ? vm.screen_mac(selected->observation.address) +
            "  " + selected->observation.address_type : "Target unavailable";
        lv_label_set_text(sound_identity_, identity.c_str());
        lv_label_set_text(sound_meta_, target_meta.c_str());
        lv_label_set_text(sound_badge_text_, presentation.badge);
        lv_obj_set_style_bg_color(sound_panel_, colors.surface, 0);
        lv_obj_set_style_text_color(sound_identity_, colors.text, 0);
        lv_obj_set_style_text_color(sound_meta_, colors.text, 0);
        lv_obj_set_style_text_color(sound_badge_text_, colors.text, 0);
        lv_obj_set_style_border_color(sound_badge_, overall_color, 0);
        lv_obj_set_style_bg_color(sound_badge_, overall_color, 0);
        lv_obj_set_style_bg_opa(sound_badge_, LV_OPA_20, 0);

        for (std::size_t i = 0; i < sound_stages_.size(); ++i) {
            auto& row = sound_stages_[i];
            const auto visual = presentation.stages[i];
            const bool done = visual == StageState::Done;
            const bool uncertain = visual == StageState::Uncertain;
            const bool failed = visual == StageState::Failed;
            const bool active = visual == StageState::Working;
            const bool ready = visual == StageState::Ready;
            const auto row_color = done ? colors.success : uncertain ? colors.warning : failed ? colors.error :
                active ? colors.info : ready ? colors.warning : colors.border;
            lv_label_set_text(row.state, view::find_my_sound::label(visual));
            lv_obj_set_style_border_color(row.box, row_color, 0);
            lv_obj_set_style_bg_color(row.box,
                (done || uncertain || failed || active || ready) ? row_color : colors.button, 0);
            lv_obj_set_style_bg_opa(row.box,
                (done || uncertain || failed || active || ready) ? LV_OPA_20 : LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(row.node, row_color, 0);
            lv_obj_set_style_bg_color(row.node, row_color, 0);
            lv_obj_set_style_bg_opa(row.node, LV_OPA_20, 0);
            // Small dashboard text always uses the theme foreground; semantic
            // colors stay on borders and muted fills for light/dark contrast.
            lv_obj_set_style_text_color(row.number, colors.text, 0);
            lv_obj_set_style_text_color(row.label, colors.text, 0);
            lv_obj_set_style_text_color(row.state, colors.text, 0);
        }

        const std::string sound_line = sound_state == SoundState::Review ?
            "Authorized tracker only; Enter confirms active sound request" :
            sound_state == SoundState::Finished ?
                (vm.bluetooth_sound_profile().empty() ? "Command accepted" :
                 vm.bluetooth_sound_profile() + " command accepted") +
                    "; playback not verified" : vm.bluetooth_sound_status();
        lv_label_set_text(sound_status_, sound_line.c_str());
        lv_obj_set_style_text_color(sound_status_, colors.text, 0);
        lv_obj_set_style_bg_color(sound_status_, colors.button, 0);
        lv_obj_set_style_border_color(sound_status_, overall_color, 0);
    }
    if (info && selected) {
        const auto& observed = selected->observation;
        const auto& classified = selected->classification;
        const std::string detail = vm.screen_name(observed.name.empty() ? "Unnamed device" : observed.name) +
            "\n" + vm.screen_mac(observed.address) + "  " + observed.address_type +
            "\nType: " + classified.type + "  Vendor: " + classified.vendor +
            "\nRSSI " + (observed.rssi >= -127 && observed.rssi <= 0 ?
                           std::to_string(observed.rssi) + " dBm" : "unknown") + "   " +
            std::to_string(selected->sightings) + " sightings" +
            (classified.detail.empty() ? "" : vm.censor_enabled() ? "\nSignature details hidden" : "\n" + classified.detail) +
            (classified.evidence.empty() ? "" : "\n" + classified.evidence);
        lv_label_set_text(detail_, detail.c_str());
        lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    } else if (devices && visible.empty()) {
        lv_label_set_text(detail_, !records.empty() ? "No matches. Press S to search again." :
                          vm.bluetooth_running() ? "Listening for nearby devices..." :
                          vm.bluetooth_status().c_str());
        lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    const std::size_t cursor = filters ? vm.bluetooth_filter_cursor() :
        actions ? vm.bluetooth_action_cursor() : vm.bluetooth_cursor();
    const std::size_t total = filters ? static_cast<std::size_t>(platform::ble::Kind::Count) + 1 :
        actions ? vm.bluetooth_action_count() : (info || fox || sound) ? 0 : devices ? visible.size() :
        sightings.size() > vm.bluetooth_feed_offset() ? sightings.size() - vm.bluetooth_feed_offset() : 0;
    const auto first = feed ? (total > rows_.size() ? total - rows_.size() : 0) :
        cursor >= rows_.size() ? cursor - rows_.size() + 1 : 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        const auto index = first + i;
        if (info || fox || sound || index >= total) { lv_obj_add_flag(row.box, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(row.box, LV_OBJ_FLAG_HIDDEN);
        const auto* record = devices ? &records[visible[index]] : feed ? &sightings[index] : selected;
        const bool highlighted = !feed && index == cursor;
        const auto tint = record ? accent(record->classification, colors) : colors.info;
        lv_obj_set_style_bg_color(row.box, highlighted ? colors.button : colors.surface, 0);
        lv_obj_set_style_border_color(row.box, highlighted ? colors.info : tint, 0);
        const bool checked = filters && (index == 0 ? vm.bluetooth_filter() == 0 :
            (vm.bluetooth_filter() & platform::ble::bit(static_cast<platform::ble::Kind>(index - 1))) != 0);
        view::widgets::set_selection_checkbox(row.checkbox, filters, checked, true, colors, colors.info);
        lv_obj_set_x(row.name, filters ? 27 : 6);
        lv_obj_set_width(row.name, filters ? 166 : 187);
        std::string name, meta;
        if (filters) {
            name = index ? platform::ble::label(static_cast<platform::ble::Kind>(index - 1)) : "All advertisements";
            meta.clear();
        } else if (actions) {
            name = index == 0 ? "Information" : index == 1 ? "Fox hunt" : "Play sound";
            meta = index == 0 ? "VIEW" : index == 1 ? "SIGNAL" : "GATT";
        } else if (record) {
            name = vm.screen_name(record->observation.name.empty() ? record->classification.type : record->observation.name);
            meta = (record->observation.rssi >= -127 && record->observation.rssi <= 0 ?
                    std::to_string(record->observation.rssi) + " dBm" : "RSSI ?") + "  " +
                (feed ? record->classification.type : std::to_string(record->sightings) + " seen");
        }
        lv_label_set_text(row.name, name.c_str());
        lv_label_set_text(row.meta, meta.c_str());
        const std::string data = record && (feed || devices) ? vm.screen_mac(record->observation.address) +
            (feed ? vm.censor_enabled() ? "  [bytes hidden]" : "  " + record->observation.raw_ad :
             "  " + record->classification.type + " / " + record->classification.vendor) : "";
        lv_label_set_text(row.data, data.c_str());
        lv_obj_set_style_text_color(row.name, record ? tint : colors.text, 0);
        lv_obj_set_style_text_color(row.meta, colors.text_disabled, 0);
        lv_obj_set_style_text_color(row.data, colors.text_disabled, 0);
    }
    set_key_guide(devices && vm.bluetooth_search_editing() ?
        "Type Query  Backspace Delete  Enter Apply  Esc Cancel" :
        feed ? "F/X Scroll  T Filter  B Build  R Record  I Keys" :
        filters ? "F/X Choose  Enter Toggle  I Keys" :
        devices ? "F/X Browse  Enter Actions  D Scan  I Keys" :
        actions ? "F/X Choose  Enter Open  I Keys" :
        sound ? (vm.bluetooth_sound_state() == viewmodel::BaseViewModel::BluetoothSoundState::Review ?
                 "Enter Play Sound  Esc Cancel" :
                 vm.bluetooth_sound_state() == viewmodel::BaseViewModel::BluetoothSoundState::Starting ?
                 "Esc Cancel" : "Enter Rescan  Esc Back") : "I Keys  Esc Back");
}
} // namespace screen
