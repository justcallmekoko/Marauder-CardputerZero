// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_hosts_screen.h"
#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"

#include <algorithm>

namespace screen {
LanHostsScreen::LanHostsScreen(viewmodel::BaseViewModel& vm, app::AssetManager& assets)
    : BaseScreen(vm, assets) { init(); }

void LanHostsScreen::build_content(lv_obj_t* content) {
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
    title_ = label(content, 8, 1, 215, 14);
    count_ = label(content, 220, 3, 92, 10);
    lv_obj_set_style_text_align(count_, LV_TEXT_ALIGN_RIGHT, 0);
    status_ = label(content, 8, 19, 304, 10);
    progress_ = lv_bar_create(content);
    lv_obj_set_pos(progress_, 8, 27);
    lv_obj_set_size(progress_, 304, 2);
    lv_bar_set_range(progress_, 0, 1000);
    lv_obj_add_flag(progress_, LV_OBJ_FLAG_HIDDEN);
    details_ = label(content, 11, 35, 298, 12);
    lv_label_set_long_mode(details_, LV_LABEL_LONG_WRAP);
    fp_heading_ = label(content, 11, 33, 180, 10);
    fp_name_ = label(content, 11, 45, 204, 14);
    fp_confidence_ = label(content, 210, 47, 99, 12);
    lv_obj_set_style_text_align(fp_confidence_, LV_TEXT_ALIGN_RIGHT, 0);
    fp_bar_ = lv_bar_create(content);
    lv_obj_set_pos(fp_bar_, 11, 66);
    lv_obj_set_size(fp_bar_, 298, 4);
    lv_bar_set_range(fp_bar_, 0, 100);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        row.box = lv_obj_create(content);
        lv_obj_remove_style_all(row.box);
        lv_obj_set_pos(row.box, 5, 29 + static_cast<int>(i) * 24);
        lv_obj_set_size(row.box, 310, 23);
        lv_obj_set_style_radius(row.box, 4, 0);
        lv_obj_set_style_bg_opa(row.box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row.box, 1, 0);
        lv_obj_clear_flag(row.box, LV_OBJ_FLAG_SCROLLABLE);
        row.name = label(row.box, 6, 3, 185, 12);
        row.checkbox = view::widgets::create_selection_checkbox(row.box, 6, 4);
        row.meta = label(row.box, 192, 5, 110, 10);
        lv_obj_set_style_text_align(row.meta, LV_TEXT_ALIGN_RIGHT, 0);
    }
    reactive::observe_obj(content, view_model().lan_subject(), [](lv_observer_t* observer, lv_subject_t*) {
        static_cast<LanHostsScreen*>(lv_observer_get_user_data(observer))->render();
    }, this);
}

void LanHostsScreen::render() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    const auto& scan = vm.lan_snapshot();
    const auto view = vm.lan_view();
    using View = viewmodel::BaseViewModel::LanView;
    const auto* iface = vm.lan_interface();
    const auto* host = vm.lan_cursor() < scan.hosts.size() ? &scan.hosts[vm.lan_cursor()] : nullptr;
    const auto visible = vm.lan_visible_hosts();
    const bool host_list = view == View::Hosts || view == View::ServiceResults;
    const auto filter_values = view == View::FilterValues ? vm.lan_filter_values() :
        std::vector<viewmodel::BaseViewModel::LanFilterValue>{};
    lv_label_set_text(title_, view == View::Methods ? "LAN / scan setup" :
        view == View::Hosts ? (vm.lan_offline() ? "LAN / saved hosts" : "LAN / live hosts") :
        view == View::ServiceSetup ? "LAN / find services" :
        view == View::ServiceEditor ? "LAN / service ports" :
        view == View::ServiceResults ? "LAN / service results" :
        view == View::FilterCategories ? "LAN / filter hosts" :
        view == View::FilterValues ? "LAN / filter values" :
        view == View::Actions ? "LAN / host actions" :
        view == View::PortSetup ? "LAN / probe ports" :
        view == View::PortEditor ? "LAN / custom ports" :
        view == View::Information ? "LAN / information" :
        view == View::Identity ? "LAN / names & services" :
        view == View::ServiceDetail ? "LAN / service detail" :
        view == View::Ports ? "LAN / open ports" : "LAN / fingerprint");
    if (view == View::Methods) lv_label_set_text(count_, "METHODS");
    else if (view == View::ServiceSetup) lv_label_set_text(count_, "SUBNET");
    else if (view == View::ServiceEditor) lv_label_set_text(count_, "CUSTOM");
    else if (view == View::PortSetup) lv_label_set_text(count_, "CHOOSE");
    else if (view == View::PortEditor) lv_label_set_text(count_, "CUSTOM");
    else if (view == View::Ports) lv_label_set_text_fmt(count_, "%u open",
        host ? static_cast<unsigned>(host->open_ports.size()) : 0u);
    else if (view == View::Fingerprint) lv_label_set_text(count_, "OS GUESS");
    else if (view == View::ServiceDetail)
        lv_label_set_text_fmt(count_, "TCP %u", scan.inspecting_port);
    else if (view == View::Identity) lv_label_set_text(count_, "IDENTITY");
    else if (view == View::FilterCategories || view == View::FilterValues)
        lv_label_set_text(count_, "FILTER");
    else if (host_list) lv_label_set_text_fmt(count_, "%u/%u HOSTS",
        static_cast<unsigned>(visible.size()), static_cast<unsigned>(scan.hosts.size()));
    else lv_label_set_text_fmt(count_, "%u hosts", static_cast<unsigned>(scan.hosts.size()));
    lv_obj_set_style_text_color(count_, colors.success, 0);
    std::string status = iface ? iface->name + " " + iface->address : "No connected interface";
    if (vm.lan_offline()) status = std::string("OFFLINE ") +
        (vm.lan_archive_partial() ? "PARTIAL " : "COMPLETE ") + iface->name +
        "  " + vm.lan_archive_label();
    else if (view == View::Methods && !vm.lan_setup_status().empty())
        status = vm.lan_setup_status();
    else if (view == View::ServiceResults && iface) status = iface->name + " " +
        std::to_string(scan.tested) + "/" + std::to_string(scan.total) + " IP  " +
        std::to_string(scan.port_checked) + "/" + std::to_string(scan.port_total) + " TCP";
    else if (view == View::Hosts && iface && scan.total == 0 &&
             scan.status == "Passive LAN observations") status += "  PASSIVE";
    else if (view == View::Hosts && iface) status += "  " + std::to_string(scan.tested) + "/" +
        std::to_string(scan.total) +
        (scan.scanning ? " LIVE" : scan.tested < scan.total ? " STOP" : " DONE");
    if (host_list && !vm.lan_filter_label().empty())
        status = vm.lan_filter_label() + "  " + std::to_string(visible.size()) + " matches";
    else if (view == View::FilterCategories) status = "Choose a host filter";
    else if (view == View::FilterValues) status = vm.lan_filter_browse() ==
        viewmodel::BaseViewModel::LanFilter::OS ? "Observed OS guesses" :
        vm.lan_filter_browse() == viewmodel::BaseViewModel::LanFilter::Type ?
            "Inferred device types" : "Observed open TCP ports";
    else if (!host_list && view != View::Methods && view != View::FilterCategories &&
             view != View::FilterValues && host) status += "  > " + host->ip +
        (view == View::Ports && host->ports_total ?
            "  " + std::to_string(host->ports_checked) + "/" + std::to_string(host->ports_total) :
            scan.probing_ports && scan.probing_ip == host->ip ? "  PROBING" : "");
    if (view == View::ServiceDetail && scan.inspecting_service) status += "  CHECKING";
    if (view == View::Identity && scan.inspecting_identity) status += "  CHECKING";
    if (view == View::Ports && host && host->ports_total)
        status = host->ip + "  " + std::to_string(host->open_ports.size()) + " open  " +
            std::to_string(host->ports_refused) + " refused  " +
            std::to_string(host->ports_no_response) + " no reply" +
            (host->ports_errors ? "  " + std::to_string(host->ports_errors) + " error" : "");
    if ((view == View::PortSetup || view == View::PortEditor ||
         view == View::ServiceSetup || view == View::ServiceEditor) && !vm.lan_port_error().empty())
        status = vm.lan_port_error();
    lv_label_set_text(status_, status.c_str());
    lv_obj_set_style_text_color(status_, !vm.lan_port_error().empty() &&
        (view == View::PortSetup || view == View::PortEditor ||
         view == View::ServiceSetup || view == View::ServiceEditor) ? colors.error :
        scan.scanning || scan.probing_ports ? colors.success : colors.info, 0);
    if (view == View::ServiceResults && scan.port_total) {
        lv_obj_remove_flag(progress_, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(progress_, static_cast<int32_t>(
            static_cast<std::uint64_t>(scan.port_checked) * 1000 / scan.port_total), LV_ANIM_OFF);
        lv_obj_set_style_bg_color(progress_, colors.border, LV_PART_MAIN);
        lv_obj_set_style_bg_color(progress_, colors.success, LV_PART_INDICATOR);
    } else if (view == View::Ports && host && host->ports_total) {
        lv_obj_remove_flag(progress_, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(progress_, static_cast<int32_t>(
            static_cast<std::uint64_t>(host->ports_checked) * 1000 / host->ports_total), LV_ANIM_OFF);
        lv_obj_set_style_bg_color(progress_, colors.border, LV_PART_MAIN);
        lv_obj_set_style_bg_color(progress_, colors.success, LV_PART_INDICATOR);
    } else lv_obj_add_flag(progress_, LV_OBJ_FLAG_HIDDEN);

    const bool fingerprint = view == View::Fingerprint && host;
    for (auto* object : {fp_heading_, fp_name_, fp_confidence_, fp_bar_}) {
        if (fingerprint) lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_y(details_, fingerprint ? 77 : 35);
    if (fingerprint) {
        const auto tone = host->os_confidence >= 75 ? colors.success :
                          host->os_confidence >= 50 ? colors.warning : colors.error;
        lv_label_set_text(fp_heading_, "BEST MATCH");
        lv_label_set_text(fp_name_, host->os_hint.c_str());
        lv_label_set_text_fmt(fp_confidence_, "%u%%  %s", host->os_confidence,
            host->os_confidence >= 75 ? "HIGH" :
            host->os_confidence >= 50 ? "MED" : "LOW");
        lv_obj_set_style_text_color(fp_name_, tone, 0);
        lv_obj_set_style_text_color(fp_confidence_, tone, 0);
        lv_bar_set_value(fp_bar_, static_cast<int32_t>(host->os_confidence), LV_ANIM_OFF);
        lv_obj_set_style_bg_color(fp_bar_, colors.border, LV_PART_MAIN);
        lv_obj_set_style_bg_color(fp_bar_, tone, LV_PART_INDICATOR);
    }

    std::string detail;
    if (host_list && scan.hosts.empty() && view == View::Hosts)
        detail = scan.status.empty() ? "No hosts yet. Press D to configure a scan." : scan.status;
    else if (host_list && scan.hosts.empty() && view == View::ServiceResults)
        detail = scan.scanning ? "Searching " + scan.port_scope + "...\nHosts appear when a TCP port answers." :
            "No hosts answered on selected ports.\nPress D to change the search.";
    else if (host_list && visible.empty()) detail = "No hosts match this filter.\nPress S to choose another.";
    else if (view == View::FilterValues && filter_values.empty())
        detail = "No values detected yet.\nReturn after scanning hosts or ports.";
    else if (view == View::Information && host) {
        const auto vendor = host->mac.empty() ? std::string("Unknown") :
            platform::wireless::vendor_for_mac(host->mac);
        detail = "IPv4  " + host->ip + "\nMAC  " + (host->mac.empty() ? "Not resolved" : vm.screen_mac(host->mac)) +
            "\nVendor  " + vendor.substr(0, 30) +
            "\nSeen  " + host->discovery + "\nTCP  " +
            (host->ports_total ? std::to_string(host->open_ports.size()) + " open / " +
                std::to_string(host->ports_refused) + " refused / " +
                std::to_string(host->ports_no_response) + " no reply" +
                (host->ports_errors ? " / " + std::to_string(host->ports_errors) + " error" : "") :
                "Not scanned") +
            (host->ports_observed_at.empty() ? "" :
                "\nScan  " + host->ports_interface + " " + host->ports_observed_at +
                (host->ports_scope.empty() ? "" : "\nPorts  " + host->ports_scope)) +
            "\nType  " + host->device_type + " (hint)" +
            "\nOS  " + host->os_hint +
            (host->os_confidence ? "  " + std::to_string(host->os_confidence) + "%" : "");
    } else if (view == View::Fingerprint && host) {
        detail = host->os_evidence + "\nHeuristic score; OS unverified";
    } else if (view == View::ServiceDetail) {
        const auto first_line = std::min(vm.lan_service_detail_scroll(), scan.service_lines.size());
        for (auto index = first_line;
             index < scan.service_lines.size() && index < first_line + 4; ++index) {
            if (!detail.empty()) detail += "\n";
            detail += scan.service_lines[index];
        }
    } else if (view == View::Identity) {
        const auto lines = vm.lan_identity_lines();
        const auto first_line = std::min(vm.lan_identity_scroll(), lines.size());
        for (auto index = first_line; index < lines.size() && index < first_line + 6; ++index) {
            if (!detail.empty()) detail += "\n";
            detail += lines[index];
        }
    } else if (view == View::PortEditor || view == View::ServiceEditor) {
        auto input = vm.lan_custom_ports();
        if (input.size() > 52) input = "..." + input.substr(input.size() - 49);
        detail = "Enter TCP ports separated by commas\n\n" +
            (input.empty() ? std::string("e.g. 22,80,443") : input + "_") +
            (view == View::ServiceEditor ? "\n\nEnter searches subnet  Esc back" :
                                           "\n\nEnter probes host  Esc back");
    } else if (view == View::Ports && host && host->open_ports.empty()) {
        detail = !host->ports_total ? "No port probe yet.\nChoose Probe ports in host actions." :
            scan.probing_ports && scan.probing_ip == host->ip ?
                "Checking " + scan.port_scope + "...\n" +
                std::to_string(host->ports_checked) + " / " + std::to_string(host->ports_total) + " checked" :
            host->ports_scanned ? "No open TCP ports answered\nin the selected range." :
                                  "Port probe stopped before completion.";
    }
    if (detail.empty()) lv_obj_add_flag(details_, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_label_set_text(details_, detail.c_str());
        lv_obj_remove_flag(details_, LV_OBJ_FLAG_HIDDEN);
    }

    const std::size_t count = view == View::Methods ? 4 :
                              view == View::FilterCategories ? 4 :
                              view == View::FilterValues ? filter_values.size() :
                              view == View::PortSetup ? 4 :
                              view == View::ServiceSetup ? 2 :
                              host_list ? visible.size() :
                              view == View::Actions ? (vm.lan_offline() ? 4 : 5) :
                              view == View::Ports && host ? host->open_ports.size() : 0;
    const std::size_t cursor = view == View::Methods ? vm.lan_method_cursor() :
                               view == View::FilterCategories || view == View::FilterValues ?
                                   vm.lan_filter_cursor() :
                               view == View::PortSetup ? vm.lan_port_setup_cursor() :
                               view == View::ServiceSetup ? vm.lan_service_cursor() :
                               host_list ? ([&] {
                                   const auto found = std::find(visible.begin(), visible.end(), vm.lan_cursor());
                                   return found == visible.end() ? std::size_t{0} :
                                       static_cast<std::size_t>(found - visible.begin());
                               }()) :
                               view == View::Actions ? vm.lan_action_cursor() : vm.lan_port_cursor();
    const std::size_t first = cursor >= rows_.size() ? cursor - rows_.size() + 1 : 0;
    for (std::size_t slot = 0; slot < rows_.size(); ++slot) {
        auto& row = rows_[slot];
        const auto index = first + slot;
        if (index >= count) { lv_obj_add_flag(row.box, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(row.box, LV_OBJ_FLAG_HIDDEN);
        const bool checkable = view == View::Methods && index < 3;
        lv_obj_set_x(row.name, checkable ? 27 : 6);
        lv_obj_set_width(row.name, checkable ? 164 : 185);
        if (view == View::Methods) {
            static constexpr unsigned bits[] = {platform::lan::Arp, platform::lan::Icmp, platform::lan::Tcp};
            static constexpr const char* names[] = {"ARP neighbor", "ICMP echo", "TCP services"};
            static constexpr const char* tags[] = {"CACHE", "PING", "4 PORTS"};
            if (index == 3) {
                lv_label_set_text(row.name, "Start discovery");
                lv_label_set_text(row.meta, "RUN >");
            } else {
                const auto bit = bits[index];
                const bool available = vm.lan_available_methods() & bit;
                lv_label_set_text(row.name, names[index]);
                lv_label_set_text(row.meta, available ? tags[index] : "UNAVAILABLE");
            }
        } else if (view == View::ServiceSetup) {
            lv_label_set_text(row.name, index == 0 ? "Important services" : "Custom ports...");
            lv_label_set_text(row.meta, index == 0 ? "23 TCP" : "KEYBOARD");
        } else if (view == View::PortSetup) {
            static constexpr const char* names[] = {
                "Important services", "First 1024 ports", "All 65535 ports", "Custom ports..."};
            static constexpr const char* tags[] = {"23 TCP", "1-1024", "1-65535", "KEYBOARD"};
            lv_label_set_text(row.name, names[index]);
            lv_label_set_text(row.meta, tags[index]);
        } else if (view == View::FilterCategories) {
            static constexpr const char* names[] = {"All hosts", "OS guess", "Device type", "Open port"};
            lv_label_set_text(row.name, names[index]);
            const auto kind = static_cast<viewmodel::BaseViewModel::LanFilter>(index);
            lv_label_set_text_fmt(row.meta, "%u HOSTS", vm.lan_filter_category_count(kind));
        } else if (view == View::FilterValues) {
            lv_label_set_text(row.name, filter_values[index].label.c_str());
            lv_label_set_text_fmt(row.meta, "%u HOSTS", filter_values[index].count);
        } else if (host_list) {
            const auto& item = scan.hosts[visible[index]];
            lv_label_set_text(row.name, item.ip.c_str());
            std::string meta;
            if (view == View::ServiceResults) {
                for (const auto& port : item.open_ports) {
                    if (!meta.empty()) meta += ",";
                    meta += std::to_string(port.number);
                    if (meta.size() > 12) { meta = std::to_string(item.open_ports.size()) + " OPEN"; break; }
                }
            } else meta = !item.dns_ptr.empty() ? item.dns_ptr.substr(0, 16) :
                          !item.mdns_ptr.empty() ? item.mdns_ptr.substr(0, 16) :
                          item.mac.empty() ? "LIVE" : vm.screen_mac(item.mac).substr(9);
            lv_label_set_text(row.meta, meta.c_str());
        } else if (view == View::Actions) {
            static constexpr const char* names[] = {
                "Information", "Probe ports", "Open ports", "OS fingerprint", "Names & services"};
            static constexpr const char* tags[] = {"HOST", "TCP SETUP", "RESULTS", "EVIDENCE", "DNS / MDNS"};
            const auto action = vm.lan_offline() && index ? index + 1 : index;
            lv_label_set_text(row.name, names[action]);
            lv_label_set_text(row.meta, tags[action]);
        } else {
            const auto& port = host->open_ports[index];
            lv_label_set_text_fmt(row.name, "TCP %u", port.number);
            lv_label_set_text(row.meta, port.service.c_str());
        }
        const bool selected = index == cursor;
        static constexpr unsigned bits[] = {platform::lan::Arp, platform::lan::Icmp, platform::lan::Tcp};
        const bool available = checkable && (vm.lan_available_methods() & bits[index]);
        view::widgets::set_selection_checkbox(row.checkbox, checkable,
            checkable && (vm.lan_methods() & bits[index]), available, colors, colors.primary);
        lv_obj_set_style_bg_color(row.box, selected ? colors.button : colors.surface, 0);
        lv_obj_set_style_border_color(row.box, selected ? colors.primary : colors.border, 0);
        lv_obj_set_style_text_color(row.name, checkable && !available ? colors.text_disabled :
                                    selected ? colors.primary : colors.text, 0);
        lv_obj_set_style_text_color(row.meta, host_list || view == View::FilterCategories ||
                                   view == View::FilterValues ||
                                   (view == View::Methods && index >= 3) ?
                                   colors.success : colors.info, 0);
    }
    set_key_guide(vm.lan_offline() && view == View::Hosts ?
                      "F/X Host  Enter Evidence  S Filter  Esc Files" :
                  view == View::Methods ? "F/X Method  Enter Select  C Link  I Keys" :
                  view == View::Hosts ? "F/X Host  Enter Actions  V Save  I Keys" :
                  view == View::FilterCategories ? "F/X Type  Enter Browse  Esc Hosts" :
                  view == View::FilterValues ? "F/X Filter  Enter Apply  Esc Back" :
                  view == View::ServiceSetup ? "F/X Scope  Enter Search/Edit  C Link  Esc Back" :
                  view == View::ServiceEditor ? "Sym+V Comma  Bksp  Enter Search  Esc" :
                  view == View::ServiceResults ? "F/X Host  Enter Actions  V Save  D New  Esc" :
                  view == View::PortSetup ? "F/X Scope  Enter Probe/Edit  Esc Actions" :
                  view == View::PortEditor ? "Sym+V Comma  Bksp  Enter Probe  Esc" :
                  view == View::ServiceDetail ? "F/X Scroll  Enter Retry  Esc Ports" :
                  view == View::Identity ? "F/X Scroll  Enter Retry  Esc Actions" :
                  view == View::Actions ? "F/X Action  Enter Open  I Keys  Esc Hosts" :
                  view == View::Ports ? "F/X Port  Enter Inspect  Esc Stop/Back" : "I Keys  Esc Actions");
}
} // namespace screen
