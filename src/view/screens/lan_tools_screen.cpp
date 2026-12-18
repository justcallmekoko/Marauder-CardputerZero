// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_tools_screen.h"
#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"
#include <algorithm>
#include <ctime>

namespace screen {
LanToolsScreen::LanToolsScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets)
    : BaseScreen(vm, assets) { init(); }

void LanToolsScreen::build_content(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto label = [&](lv_obj_t* parent, int x, int y, int width, int size) {
        auto* item = lv_label_create(parent);
        lv_obj_set_pos(item, x, y);
        lv_obj_set_width(item, width);
        const auto* font = assets().load_standard_font(size);
        lv_obj_set_style_text_font(item, font ? font : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(item, colors.text, 0);
        lv_label_set_long_mode(item, LV_LABEL_LONG_CLIP);
        return item;
    };
    title_ = label(content, 9, 3, 302, 13);
    link_ = label(content, 9, 21, 302, 10);
    summary_ = label(content, 9, 37, 302, 10);
    detail_ = label(content, 9, 55, 302, 11);
    lv_label_set_long_mode(detail_, LV_LABEL_LONG_WRAP);
    progress_ = lv_bar_create(content);
    lv_obj_set_pos(progress_, 9, 48);
    lv_obj_set_size(progress_, 302, 3);
    lv_bar_set_range(progress_, 0, 100);
    for (unsigned i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        row.box = lv_obj_create(content);
        lv_obj_remove_style_all(row.box);
        lv_obj_set_pos(row.box, 7, 53 + static_cast<int>(i) * 17);
        lv_obj_set_size(row.box, 306, 16);
        lv_obj_set_style_radius(row.box, 3, 0);
        lv_obj_set_style_border_width(row.box, 1, 0);
        lv_obj_set_style_bg_opa(row.box, LV_OPA_COVER, 0);
        lv_obj_clear_flag(row.box, LV_OBJ_FLAG_SCROLLABLE);
        row.name = label(row.box, 23, 1, 155, 10);
        row.meta = label(row.box, 181, 1, 116, 9);
        row.checkbox = view::widgets::create_selection_checkbox(row.box, 3, 1);
    }
    reactive::observe_obj(content, view_model().lan_tools_subject(), [](lv_observer_t* observer, lv_subject_t*) {
        static_cast<LanToolsScreen*>(lv_observer_get_user_data(observer))->render();
    }, this);
}

void LanToolsScreen::render() {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto& vm = view_model();
    using View = viewmodel::BaseViewModel::LanToolsView;
    const auto view = vm.lan_tools_view();
    const auto& activity = vm.lan_activity_snapshot();
    const auto& udp = vm.lan_udp_snapshot();
    const auto* iface = vm.lan_tools_interface();
    const std::string link = iface ? iface->name + "  " + iface->address : "No connected LAN link";
    lv_label_set_text(title_, view == View::Activity ? "LAN / LIVE ACTIVITY" :
        view == View::ActivityDetail ? "LAN / ANNOUNCEMENT" :
        view == View::UdpSetup ? "LAN / UDP SERVICES" :
        view == View::UdpResults ? "LAN / UDP RESULTS" : "LAN / UDP RESPONSE");
    lv_label_set_text(link_, link.c_str());
    lv_obj_set_style_text_color(link_, colors.info, 0);
    std::string summary;
    if (view == View::Activity || view == View::ActivityDetail)
        summary = std::to_string(activity.total) + " EVENTS  /  " +
                  std::to_string(activity.devices) + " DEVICES  /  " +
                  (activity.running ? "LIVE" : "PAUSED");
    else if (view == View::UdpSetup)
        summary = vm.lan_tools_message().empty() ? "Choose probes, then start" : vm.lan_tools_message();
    else summary = "R " + std::to_string(udp.results.size()) +
                   "  N " + std::to_string(udp.no_reply) +
                   "  C " + std::to_string(udp.closed) +
                   "  E " + std::to_string(udp.errors) + "  " +
                   std::to_string(udp.tested) + "/" + std::to_string(udp.total);
    lv_label_set_text(summary_, summary.c_str());
    lv_obj_set_style_text_color(summary_, view == View::UdpSetup && !vm.lan_tools_message().empty() ?
        colors.error : colors.success, 0);
    if (view == View::UdpResults || view == View::UdpDetail) {
        const auto percent = udp.total ? 100 * udp.tested / udp.total : 0;
        lv_bar_set_value(progress_, static_cast<int32_t>(percent), LV_ANIM_OFF);
        lv_obj_set_style_bg_color(progress_, colors.border, LV_PART_MAIN);
        lv_obj_set_style_bg_color(progress_, colors.info, LV_PART_INDICATOR);
        lv_obj_remove_flag(progress_, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(progress_, LV_OBJ_FLAG_HIDDEN);
    const bool details = view == View::ActivityDetail || view == View::UdpDetail;
    if (details) {
        std::string text;
        if (view == View::ActivityDetail && vm.lan_tools_cursor() < activity.events.size()) {
            const auto& item = activity.events[vm.lan_tools_cursor()];
            char when[20]{};
            const auto value = static_cast<std::time_t>(item.time);
            std::tm local{};
#if defined(_WIN32)
            localtime_s(&local, &value);
#else
            localtime_r(&value, &local);
#endif
            std::strftime(when, sizeof(when), "%H:%M:%S", &local);
            text = "TYPE  " + item.protocol + "  " + when + "\nIP  " +
                   (item.ip.empty() ? "Unreported" : item.ip) + "\nMAC  " +
                   vm.screen_mac(item.mac) + "\n" + vm.screen_text(item.summary);
        } else if (view == View::UdpDetail && vm.lan_tools_cursor() < udp.results.size()) {
            const auto& item = udp.results[vm.lan_tools_cursor()];
            text = "HOST  " + item.ip + "\nSERVICE  " + item.service + " / UDP " +
                   std::to_string(item.port) + "\nRESPONSE  " + item.detail +
                   "\nConfirmed protocol reply";
        }
        lv_label_set_text(detail_, text.c_str());
        lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    const bool setup = view == View::UdpSetup;
    const bool activity_list = view == View::Activity;
    const bool results = view == View::UdpResults;
    const std::size_t count = setup ? 4 : activity_list ? activity.events.size() :
                              results ? udp.results.size() : 0;
    const std::size_t cursor = std::min(vm.lan_tools_cursor(), count ? count - 1 : 0);
    const std::size_t first = count > 4 ? std::min(cursor > 2 ? cursor - 2 : 0, count - 4) : 0;
    for (unsigned row_index = 0; row_index < rows_.size(); ++row_index) {
        auto& row = rows_[row_index];
        const auto index = first + row_index;
        if (details || index >= count) {
            lv_obj_add_flag(row.box, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row.box, LV_OBJ_FLAG_HIDDEN);
        const bool selected = index == cursor;
        lv_obj_set_style_bg_color(row.box, selected ? colors.button : colors.surface, 0);
        lv_obj_set_style_border_color(row.box, selected ? colors.info : colors.border, 0);
        std::string name, meta;
        if (setup) {
            static constexpr const char* names[] = {"DNS / 53", "NTP / 123", "CoAP / 5683", "START UDP SEARCH"};
            name = names[index];
            if (index < 3) meta = vm.lan_udp_services() & (1u << index) ? "ON" : "OFF";
            else meta = "ENTER";
            view::widgets::set_selection_checkbox(row.checkbox, index < 3,
                index < 3 && (vm.lan_udp_services() & (1u << index)), true, colors, colors.info);
        } else {
            view::widgets::set_selection_checkbox(row.checkbox, false, false, true, colors, colors.info);
            if (activity_list) {
                const auto& item = activity.events[index];
                name = item.protocol + "  " + (item.ip.empty() ? vm.screen_mac(item.mac) : item.ip);
                meta = vm.screen_text(item.summary);
            } else {
                const auto& item = udp.results[index];
                name = item.service + "  " + item.ip;
                meta = "UDP " + std::to_string(item.port);
            }
        }
        lv_label_set_text(row.name, name.c_str());
        lv_label_set_text(row.meta, meta.c_str());
        lv_obj_set_style_text_color(row.name, selected ? colors.text : colors.info, 0);
        lv_obj_set_style_text_color(row.meta, colors.text_disabled, 0);
    }
    if (activity_list && activity.events.empty()) {
        const auto message = vm.lan_tools_message().empty() ? activity.status : vm.lan_tools_message();
        lv_label_set_text(detail_, (message.empty() ? "Waiting for LAN announcements" : message).c_str());
        lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    } else if (results && udp.results.empty()) {
        const std::string message = udp.running ? "Probing selected UDP services..." :
            (udp.status.empty() ? "No validated service replies" : udp.status);
        lv_label_set_text(detail_, message.c_str());
        lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    }
    set_key_guide(view == View::Activity ? "D Start/Stop C Link Enter Info Esc Back" :
        view == View::UdpSetup ? "C Link Enter Toggle/Start Esc Back" :
        view == View::UdpResults ? "D Setup Enter Info Esc Back" : "Esc Back");
}
} // namespace screen
