// SPDX-License-Identifier: AGPL-3.0-only
#include "evidence_files_screen.h"
#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"
#include <ctime>

namespace screen {
namespace {
std::string date_label(std::int64_t epoch) {
    const auto value = static_cast<std::time_t>(epoch);
    std::tm time{};
#if defined(_WIN32)
    if (localtime_s(&time, &value) != 0) return "Unknown date";
#else
    if (!localtime_r(&value, &time)) return "Unknown date";
#endif
    char text[24]{};
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &time);
    return text;
}
std::string size_label(std::uintmax_t bytes) {
    if (bytes >= 1048576) return std::to_string(bytes / 1048576) + " MiB";
    if (bytes >= 1024) return std::to_string(bytes / 1024) + " KiB";
    return std::to_string(bytes) + " B";
}
}
EvidenceFilesScreen::EvidenceFilesScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets)
    : BaseScreen(vm, assets) { init(); }
void EvidenceFilesScreen::build_content(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto label = [&](lv_obj_t* parent, int x, int y, int width, int size) {
        auto* object = lv_label_create(parent);
        lv_obj_set_pos(object, x, y);
        lv_obj_set_width(object, width);
        lv_label_set_long_mode(object, LV_LABEL_LONG_DOT);
        auto* font = assets().load_standard_font(size);
        lv_obj_set_style_text_font(object, font ? font : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(object, colors.text, 0);
        return object;
    };
    title_ = label(content, 8, 2, 230, 12);
    count_ = label(content, 237, 3, 75, 10);
    lv_obj_set_style_text_align(count_, LV_TEXT_ALIGN_RIGHT, 0);
    message_ = label(content, 9, 123, 302, 10);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        row.box = lv_obj_create(content);
        lv_obj_remove_style_all(row.box);
        lv_obj_set_pos(row.box, 6, 20 + static_cast<int>(i) * 25);
        lv_obj_set_size(row.box, 308, 23);
        lv_obj_set_style_radius(row.box, 4, 0);
        lv_obj_set_style_bg_opa(row.box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row.box, 1, 0);
        lv_obj_clear_flag(row.box, LV_OBJ_FLAG_SCROLLABLE);
        row.name = label(row.box, 7, 1, 293, 11);
        row.meta = label(row.box, 7, 12, 293, 10);
    }
    reactive::observe_obj(content, view_model().evidence_subject(), [](lv_observer_t* observer, lv_subject_t*) {
        static_cast<EvidenceFilesScreen*>(lv_observer_get_user_data(observer))->render();
    }, this);
}
void EvidenceFilesScreen::render() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    const auto kind = vm.evidence_kind();
    const auto page = vm.evidence_view();
    using Page = viewmodel::BaseViewModel::EvidenceView;
    if (page != last_view_) { first_ = 0; last_view_ = page; }
    const bool lan = kind == platform::evidence::Kind::Lan;
    lv_label_set_text(title_, page == Page::Drives ? "Export / USB drive" :
        page == Page::Details ? "Bluetooth / capture file" : lan ? "LAN / saved sessions" :
        "Bluetooth / evidence files");
    const auto count = page == Page::Drives ? vm.evidence_drives().size() : vm.evidence_files().size();
    lv_label_set_text_fmt(count_, "%u %s", static_cast<unsigned>(count),
        page == Page::Drives ? "DRIVES" : "FILES");
    lv_obj_set_style_text_color(count_, colors.info, 0);
    const auto cursor = vm.evidence_cursor();
    if (cursor < first_) first_ = cursor;
    if (cursor >= first_ + rows_.size()) first_ = cursor + 1 - rows_.size();
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        const auto index = first_ + i;
        if (page == Page::Details || index >= count) {
            lv_obj_add_flag(row.box, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row.box, LV_OBJ_FLAG_HIDDEN);
        std::string name, meta;
        if (page == Page::Drives) {
            const auto& drive = vm.evidence_drives()[index];
            name = drive.label.empty() ? drive.interface : drive.label;
            meta = drive.interface + (drive.read_only ? "  READ ONLY" : "  USB storage");
        } else {
            const auto& file = vm.evidence_files()[index];
            name = file.name;
            meta = lan ? std::string(file.partial ? "PARTIAL  " : "COMPLETE  ") +
                std::to_string(file.reports) + " hosts  " + date_label(file.modified) + "  " +
                size_label(file.bytes) :
                std::to_string(file.reports) + " reports  " + date_label(file.modified) + "  " +
                size_label(file.bytes);
        }
        lv_label_set_text(row.name, name.c_str());
        lv_label_set_text(row.meta, meta.c_str());
        lv_obj_set_style_bg_color(row.box, index == cursor ? colors.button : colors.surface, 0);
        lv_obj_set_style_border_color(row.box, index == cursor ? colors.info : colors.border, 0);
        lv_obj_set_style_text_color(row.name, colors.text, 0);
        lv_obj_set_style_text_color(row.meta, index == cursor ? colors.info : colors.text_disabled, 0);
    }
    std::string message = vm.evidence_message();
    if (page == Page::Details && cursor < vm.evidence_files().size()) {
        const auto& file = vm.evidence_files()[cursor];
        message = file.name + "\n" + date_label(file.modified) + "\n" + size_label(file.bytes) +
            "\n\nTimestamped HCI advertising reports.\nAddress, type, RSSI and received AD bytes.\nE exports this JSONL file to USB.";
    }
    lv_label_set_text(message_, message.c_str());
    lv_label_set_long_mode(message_, page == Page::Details ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
    lv_obj_set_pos(message_, 9, page == Page::Details || count == 0 ? 24 : 123);
    lv_obj_set_style_text_color(message_, vm.evidence_busy() ? colors.warning : colors.text_disabled, 0);
    set_key_guide(vm.evidence_busy() ? "Exporting..." :
        page == Page::Drives ? "F/X Drive  Enter Export  R Refresh  Esc Back" :
        page == Page::Details ? "E Export  Esc Files" :
        lan ? "F/X Session  Enter Hosts  E USB  R Refresh" :
              "F/X Capture  Enter Info  E USB  R Refresh");
}
} // namespace screen
