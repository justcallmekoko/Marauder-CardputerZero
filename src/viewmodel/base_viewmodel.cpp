/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-License-Identifier: MIT
 */

#include "base_viewmodel.h"

#include "display_format.h"
#include "system_diagnostics.h"
#include "radio_power.h"
#include "channel_survey.h"
#include "remote_id_channels.h"
#include "wardrive_plan.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <cctype>
#include <cmath>
#include <ctime>
#include <fstream>
#include <cstdio>

#include <algorithm>
#include <sstream>
#include <system_error>
#include <iterator>
#include <memory>
#include <map>
#include <random>
#include <set>
#include <tuple>
#include <utility>
#include <cstring>
#if defined(__linux__) && !USE_DESKTOP
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace viewmodel {
namespace {
constexpr const char* brightness_path = "/sys/class/backlight/backlight/brightness";
constexpr std::size_t kPortalDetailPageBytes = 88;

int backlight_value(const char* path) {
    int n = -1;
    std::ifstream(path) >> n;
    return n;
}

std::pair<std::string,std::string> active_wifi_profile() {
#if defined(__linux__) && !USE_DESKTOP
    FILE* pipe = popen("LC_ALL=C /usr/bin/nmcli -w 1 -t -e no -f TYPE,UUID,NAME connection show --active 2>/dev/null", "r");
    if (!pipe) return {};
    std::pair<std::string,std::string> profile;
    char buffer[1024];
    unsigned count = 0;
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        std::string line(buffer);
        const std::string prefix = "802-11-wireless:";
        if (line.compare(0, prefix.size(), prefix) != 0) continue;
        const auto sep = line.find(':', prefix.size());
        if (sep == std::string::npos) continue;
        auto uuid = line.substr(prefix.size(), sep - prefix.size());
        if (uuid.size() != 36 || uuid.find_first_not_of("abcdefABCDEF0123456789-") != std::string::npos) continue;
        auto name = line.substr(sep + 1);
        name.erase(name.find_last_not_of("\r\n") + 1);
        profile = {uuid, name};
        ++count;
    }
    if (pclose(pipe) == 0 && count == 1) return profile;
#endif
    return {};
}

int page_to_int(model::AppPage page) { return static_cast<int>(page); }
std::string mac_text(const uint8_t mac[6]) {
    char text[18];
    std::snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}
void merge_remote_record(RemoteIdRecord& target, const RemoteIdRecord& source) {
    if (source.hasUasId && remoteIdShouldReplaceBasicId(target.idType, target.hasUasId, source.idType)) {
        std::memcpy(target.uasId, source.uasId, sizeof(target.uasId));
        target.hasUasId = true;
        target.idType = source.idType;
        target.uaType = source.uaType;
    }
    if (source.hasOperatorId) {
        std::memcpy(target.operatorId, source.operatorId, sizeof(target.operatorId));
        target.hasOperatorId = true;
    }
    if (source.hasDescription) {
        std::memcpy(target.description, source.description, sizeof(target.description));
        target.hasDescription = true;
    }
    if (source.hasLocation) {
        remoteIdUpdateLocation(target, source.latitudeE7, source.longitudeE7);
        target.altitudeGeoM = source.altitudeGeoM;
        target.altitudePressureM = source.altitudePressureM;
        target.heightM = source.heightM;
        target.horizontalSpeedMps = source.horizontalSpeedMps;
        target.verticalSpeedMps = source.verticalSpeedMps;
        target.directionDeg = source.directionDeg;
        target.operationalStatus = source.operationalStatus;
        target.altitudeGeoValid = source.altitudeGeoValid;
        target.horizontalSpeedValid = source.horizontalSpeedValid;
        target.directionValid = source.directionValid;
    }
    if (source.hasOperatorLocation) {
        target.hasOperatorLocation = true;
        target.operatorLatitudeE7 = source.operatorLatitudeE7;
        target.operatorLongitudeE7 = source.operatorLongitudeE7;
        target.operatorAltitudeGeoM = source.operatorAltitudeGeoM;
        target.operatorAltitudeValid = source.operatorAltitudeValid;
    }
    target.hasAuthentication |= source.hasAuthentication;
}
void edit_recon_query(std::string& query, uint32_t key) {
    if (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL) {
        if (!query.empty()) query.pop_back();
    } else if (key >= 32 && key <= 126 && query.size() < 24) {
        query.push_back(static_cast<char>(key));
    }
}
std::string geofence_coordinate_text(int32_t e7) {
    char text[24]{};
    std::snprintf(text, sizeof(text), "%.7f", static_cast<double>(e7) / 1e7);
    return text;
}
std::string geofence_radius_text(unsigned feet) {
    char text[20]{};
    std::snprintf(text, sizeof(text), "%.3f", feet / 5280.0);
    return text;
}
platform::MonitorIdentity monitor_identity(const platform::wireless::AdapterInfo& adapter,
                                           bool recovery_only) {
    return {adapter.stable_id, adapter.interface_name, adapter.ifindex,
            adapter.permanent_mac ? adapter.mac_address : std::string{}, adapter.device_path,
            adapter.phy_path, recovery_only};
}
}

BaseViewModel::BaseViewModel()
    : title_subject_(model_.app_title()),
      dark_mode_subject_(model_.dark_mode()),
      current_page_subject_(page_to_int(model_.current_page())),
      battery_display_subject_(static_cast<int>(model_.battery_display())),
      marauder_menu_generation_subject_(0),
      dashboard_summary_subject_("Collecting system information..."),
      diagnostics_detail_subject_("Collecting system information..."),
      diagnostics_generation_subject_(0),
      adapter_detail_subject_("Collecting wireless adapters..."),
      wifi_scan_subject_("SELECT AN ADAPTER FIRST"),
      quit_requested_subject_(false) {
    if (!expansion_usb_.apply(model_.expansion_usb_enabled()) &&
        model_.expansion_usb_enabled())
        resource_error_ = expansion_usb_.error();
    lv_image_cache_resize(model_.cache_kib() * 1024U, false);
    wifi_scan_timer_ = lv_timer_create(wifi_scan_timer_cb, 100, this);
    original_light_ = backlight_value(brightness_path);
    light_max_ = backlight_value("/sys/class/backlight/backlight/max_brightness");
    gps_id_ = model::saved_gps_id();
    if (!gps_id_.empty())
        gps_status_.set(gps_session_.start(gps_id_) ? "Wait" : "Unavailable");
    radio_session_ = platform::begin_radio_session();
    refresh_radios();
    activity_tick_ = lv_tick_get();
    if (model_.brightness() && original_light_ >= 0 && light_max_ > 0)
        set_light(std::max(1, static_cast<int>(model_.brightness()) * light_max_ / 100));
    refresh_diagnostics();
#if defined(__linux__) && !USE_DESKTOP
    std::vector<std::pair<std::string, platform::MonitorSession*>> restore;
    for (const auto& id : model_.monitor_preferences())
        restore.emplace_back(id, &monitor_session_for(id));
    if (!restore.empty()) {
        try {
            const auto cached_adapters = adapters_;
            monitor_restore_job_ = std::async(std::launch::async, [restore, cached_adapters] {
                MonitorRestoreResult result;
                std::unordered_map<std::string, platform::wireless::AdapterInfo> discovered;
                std::unordered_map<std::string, std::string> discovery_errors;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
                for (unsigned attempt = 0; attempt < 3 && result.started.size() < restore.size() &&
                                           std::chrono::steady_clock::now() < deadline; ++attempt) {
                    if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(250 * attempt));
                    auto catalog = platform::wireless::enumerate_identity();
                    for (const auto& [id, session] : restore) {
                        if (std::chrono::steady_clock::now() >= deadline) break;
                        if (std::find(result.started.begin(), result.started.end(), id) != result.started.end()) continue;
                        auto live = std::find_if(catalog.adapters.begin(), catalog.adapters.end(),
                            [&](const auto& adapter) { return adapter.stable_id == id; });
                        if (live == catalog.adapters.end()) continue;
                        const auto cached = std::find_if(cached_adapters.begin(), cached_adapters.end(),
                            [&](const auto& adapter) { return adapter.stable_id == id; });
                        if (cached == cached_adapters.end()) {
                            // A USB adapter can appear after the constructor's initial
                            // inventory. Probe it in this worker before creating an owner;
                            // an identity-only record has no safe channel plan.
                            const bool usable = platform::wireless::populate_monitor_capabilities(*live);
                            if (!usable) {
                                discovery_errors[id] =
                                    live->monitor_mode == platform::wireless::CapabilityState::Supported ?
                                    "Saved monitor restore failed: PHY query returned no usable frequencies" :
                                    "Saved monitor restore failed: " + live->capability_note;
                                continue;
                            }
                            discovered[id] = *live;
                            discovery_errors.erase(id);
                        } else {
                            live->bands = cached->bands;
                            live->frequencies = cached->frequencies;
                            live->monitor_mode = cached->monitor_mode;
                            live->capability_note = cached->capability_note;
                        }
                        const auto use = platform::wireless::connection_use(live->interface_name);
                        if (use == platform::wireless::ConnectionUse::Connected ||
                            use == platform::wireless::ConnectionUse::Hotspot) continue;
                        auto identity = monitor_identity(*live, live->monitor_status == "On");
                        if (session->start(identity) == "Monitor on") result.started.push_back(id);
                    }
                }
                auto verified = platform::wireless::enumerate_identity();
                for (auto it = result.started.begin(); it != result.started.end();) {
                    const auto session = std::find_if(restore.begin(), restore.end(),
                        [&](const auto& item) { return item.first == *it; });
                    const auto health = session == restore.end() ? platform::MonitorHealth{} : session->second->health();
                    const auto live = std::find_if(verified.adapters.begin(), verified.adapters.end(), [&](const auto& item) {
                        return item.stable_id == *it && item.monitor_status == "On" &&
                               monitor_identity(item, true) == health.identity;
                    });
                    if (!health.ready || live == verified.adapters.end()) {
                        if (session != restore.end()) (void)session->second->stop();
                        it = result.started.erase(it);
                    } else ++it;
                }
                for (auto& live : verified.adapters) {
                    const auto cached = std::find_if(cached_adapters.begin(), cached_adapters.end(), [&](const auto& item) {
                        return item.stable_id == live.stable_id;
                    });
                    if (cached != cached_adapters.end()) {
                        live.frequencies = cached->frequencies; live.bands = cached->bands;
                        live.monitor_mode = cached->monitor_mode; live.capability_note = cached->capability_note;
                    } else if (const auto found = discovered.find(live.stable_id); found != discovered.end()) {
                        live.frequencies = found->second.frequencies; live.bands = found->second.bands;
                        live.monitor_mode = found->second.monitor_mode;
                        live.capability_note = found->second.capability_note;
                    }
                }
                verified.adapters.erase(std::remove_if(verified.adapters.begin(), verified.adapters.end(),
                    [&](const auto& live) {
                        return discovery_errors.count(live.stable_id) != 0 &&
                            std::any_of(restore.begin(), restore.end(), [&](const auto& saved) {
                                return saved.first == live.stable_id;
                            });
                    }), verified.adapters.end());
                result.adapters = std::move(verified.adapters);
                if (!discovery_errors.empty()) result.message = discovery_errors.begin()->second;
                else if (result.started.size() < restore.size()) result.message = "Some saved monitors were unavailable or busy";
                return result;
            });
        } catch (const std::system_error&) {
            adapter_error_ = "Saved monitor restore unavailable";
        }
    }
#endif
}

BaseViewModel::~BaseViewModel() {
    rid_bcast_stop_tx();
    lan_session_.stop();
    if (attack_kind_ != AttackKind::None) {
        // Every monitor request is deadline-bound and start/stop/recovery use
        // bounded reap escalation. This budget covers the longest worker path
        // (tune + begin + cleanup), then one final bounded END request.
        handshake_switch_pending_ = false;
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Stopped;
        if (attack_job_.valid()) {
            auto ready = attack_job_.wait_for(std::chrono::milliseconds(platform::kMonitorTaskMaxMs));
            if (ready != std::future_status::ready)
                ready = attack_job_.wait_for(std::chrono::milliseconds(
                    platform::kAttackShutdownMaxMs - platform::kMonitorTaskMaxMs -
                    platform::kMonitorRequestTimeoutMs));
            // A late worker still owns references to this model. Wait for its
            // bounded helper I/O to finish rather than terminating the entire
            // app during an ordinary exit or leaving a dangling reference.
            if (ready != std::future_status::ready) attack_job_.wait();
            try { (void)attack_job_.get(); } catch (...) {}
        }
        if (!attack_job_.valid()) {
            if (attack_kind_ == AttackKind::Handshake)
                (void)monitor_session_for(attack_adapter_id_).finish_handshake();
            else (void)monitor_session_for(attack_adapter_id_).end_attack();
        }
        attack_kind_ = AttackKind::None;
    }
    evil_portal_session_.stop();
    portal_credentials_cancel_->store(true);
    if (portal_credentials_read_job_.valid()) portal_credentials_read_job_.wait();
    if (portal_credentials_export_job_.valid()) portal_credentials_export_job_.wait();
    recon_progress_->cancel = true;
    if (recon_job_.valid()) recon_job_.wait();
    pcap_export_cancel_->store(true);
    if (pcap_devices_job_.valid()) pcap_devices_job_.wait();
    if (pcap_mount_job_.valid()) pcap_mount_job_.wait();
    if (pcap_export_job_.valid()) pcap_export_job_.wait();
    if (map_job_.valid()) { map_progress_.cancel = true; map_job_.wait(); }
    wardrive_progress_.cancel = true;
    if (wardrive_upload_job_.valid()) wardrive_upload_job_.wait();
    wardrive_stats_progress_->cancel = true;
    if (wardrive_stats_job_.valid()) wardrive_stats_job_.wait();
    portal_import_cancel_ = true;
    if (portal_import_job_.valid()) portal_import_job_.wait();
    if (portal_mount_job_.valid()) portal_mount_job_.wait();
    if (portal_list_job_.valid()) portal_list_job_.wait();
    if (credential_devices_job_.valid()) credential_devices_job_.wait();
    if (credential_mount_job_.valid()) credential_mount_job_.wait();
    if (credential_inspect_job_.valid()) credential_inspect_job_.wait();
    if (credential_import_job_.valid()) credential_import_job_.wait();
    if (credential_check_job_.valid()) credential_check_job_.wait();
    if (update_job_.valid()) update_job_.wait();
    if (c5_job_.valid()) c5_job_.wait();
    bluetooth_advertise_session_.stop();
    bluetooth_raw_hci_session_.stop();
    (void)bluetooth_sound_session_.stop();
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    gps_log_.stop();
    pcap_capture_.stop();
    if (changed_light_) set_light(original_light_);
    if (wifi_scan_timer_) {
        lv_timer_delete(wifi_scan_timer_);
        wifi_scan_timer_ = nullptr;
    }
    stop_wifi_capture();
    if (radio_job_.valid()) radio_job_.wait();
    if (monitor_job_.valid()) monitor_job_.wait();
    if (monitor_restore_job_.valid()) monitor_restore_job_.wait();
    for (auto& [id, session] : monitor_sessions_) session->stop();
    if (gnss_power_job_.valid()) {
        try {
            const auto result = gnss_power_job_.get();
            gnss_backup_ready_ = result.success;
        } catch (...) {}
    }
    gps_session_.stop();
    if (model_.gnss_backup_on_exit() && !gps_id_.empty() && !gnss_backup_ready_) {
        const auto result = platform::gps::prepare_backup();
        if (!result.success) std::fprintf(stderr, "GNSS backup on exit: %s\n", result.message.c_str());
    }
    platform::end_radio_session(radio_session_);
    (void)expansion_usb_.restore();
}
lv_subject_t* BaseViewModel::title_subject() { return title_subject_.native(); }
lv_subject_t* BaseViewModel::dark_mode_subject() { return dark_mode_subject_.native(); }
lv_subject_t* BaseViewModel::current_page_subject() { return current_page_subject_.native(); }
lv_subject_t* BaseViewModel::marauder_menu_generation_subject() { return marauder_menu_generation_subject_.native(); }
lv_subject_t* BaseViewModel::dashboard_summary_subject() { return dashboard_summary_subject_.native(); }
lv_subject_t* BaseViewModel::diagnostics_detail_subject() { return diagnostics_detail_subject_.native(); }
lv_subject_t* BaseViewModel::diagnostics_generation_subject() { return diagnostics_generation_subject_.native(); }
lv_subject_t* BaseViewModel::adapter_detail_subject() { return adapter_detail_subject_.native(); }
lv_subject_t* BaseViewModel::wifi_scan_subject() { return wifi_scan_subject_.native(); }
lv_subject_t* BaseViewModel::quit_requested_subject() { return quit_requested_subject_.native(); }
platform::MonitorSession& BaseViewModel::monitor_session_for(const std::string& stable_id) {
    std::lock_guard<std::mutex> lock(monitor_sessions_mutex_);
    auto& session = monitor_sessions_[stable_id];
    if (!session) session = std::make_unique<platform::MonitorSession>();
    return *session;
}

void BaseViewModel::queue_monitor_reconcile(const std::string& stable_id,
                                            const platform::wireless::AdapterInfo* adapter,
                                            bool active) {
    std::lock_guard<std::mutex> lock(monitor_reconcile_mutex_);
    pending_monitor_reconcile_ = MonitorReconcileResult{stable_id,
        adapter ? *adapter : platform::wireless::AdapterInfo{}, adapter != nullptr, active};
}

void BaseViewModel::clear_stale_monitor_owner(const std::string& stable_id) {
    queue_monitor_reconcile(stable_id, nullptr, false);
}

void BaseViewModel::apply_pending_monitor_reconcile() {
    std::optional<MonitorReconcileResult> reconciled;
    {
        std::lock_guard<std::mutex> lock(monitor_reconcile_mutex_);
        reconciled = std::move(pending_monitor_reconcile_);
        pending_monitor_reconcile_.reset();
    }
    if (!reconciled) return;
    if (reconciled->has_adapter) {
        const auto cached = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& item) {
            return item.stable_id == reconciled->stable_id;
        });
        if (cached != adapters_.end()) {
            reconciled->adapter.frequencies = cached->frequencies;
            reconciled->adapter.bands = cached->bands;
            reconciled->adapter.monitor_mode = cached->monitor_mode;
            reconciled->adapter.capability_note = cached->capability_note;
            *cached = reconciled->adapter;
        } else adapters_.push_back(reconciled->adapter);
        if (model_.selected_adapter_id() == reconciled->stable_id) {
            const auto updated = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& item) {
                return item.stable_id == reconciled->stable_id;
            });
            if (updated != adapters_.end()) {
                wifi_scan_interface_ = updated->interface_name;
                wifi_frequencies_ = updated->frequencies;
            }
        }
    }
    if (reconciled->active) active_monitor_ids_.insert(reconciled->stable_id);
    else active_monitor_ids_.erase(reconciled->stable_id);
    if (model_.selected_adapter_id() == reconciled->stable_id)
        monitor_owner_ = reconciled->active ? reconciled->stable_id : std::string{};
}

std::string BaseViewModel::reconcile_selected_monitor() {
    const auto selected_id = model_.selected_adapter_id();
    if (selected_id.empty()) return "Select a WiFi adapter first";
    if (monitor_busy()) return "Radio mode is changing";
    auto catalog = platform::wireless::enumerate_identity();
    const auto found = std::find_if(catalog.adapters.begin(), catalog.adapters.end(), [&](const auto& adapter) {
        return adapter.stable_id == selected_id;
    });
    if (found == catalog.adapters.end()) {
        clear_stale_monitor_owner(selected_id);
        return catalog.error.empty() ? "Selected adapter stable ID is unavailable" : catalog.error;
    }
    if (found->monitor_status != "On") {
        clear_stale_monitor_owner(selected_id);
        return "Monitor recovery refused: selected adapter is not in monitor mode";
    }
    auto live = *found;
    auto identity = monitor_identity(live, true);
    auto& session = monitor_session_for(selected_id);
    const auto health = session.health();
    const bool busy = attack_kind_ != AttackKind::None || wifi_scan_running_ ||
                      pcap_capture_.active() || wifi_hop_job_.valid();
    const auto gate = platform::monitor_recovery_gate(selected_id, live.stable_id, true, false,
                                                       busy, health, identity);
    if (gate == platform::MonitorRecoveryGate::Ready) {
        queue_monitor_reconcile(selected_id, &live, true); return {};
    }
    if (gate == platform::MonitorRecoveryGate::Busy) {
        clear_stale_monitor_owner(selected_id);
        return "Monitor helper is stale; stop the active radio operation before recovery";
    }
    if (gate != platform::MonitorRecoveryGate::Restart) {
        clear_stale_monitor_owner(selected_id);
        return "Monitor recovery refused: adapter identity or mode changed";
    }
    clear_stale_monitor_owner(selected_id);
    (void)session.stop();
    const auto started = session.start(identity);
    if (started != "Monitor on") { (void)session.stop(); return "Monitor helper recovery failed: " + started; }
    auto verified = platform::wireless::enumerate_identity();
    const auto current = std::find_if(verified.adapters.begin(), verified.adapters.end(), [&](const auto& adapter) {
        return adapter.stable_id == selected_id && adapter.monitor_status == "On" &&
               monitor_identity(adapter, true) == identity;
    });
    const auto ready = session.health();
    if (current == verified.adapters.end() || !ready.ready || !(ready.identity == identity)) {
        (void)session.stop(); clear_stale_monitor_owner(selected_id);
        return "Monitor helper recovery rejected: adapter identity changed";
    }
    queue_monitor_reconcile(selected_id, &*current, true);
    return {};
}

std::string BaseViewModel::tune_monitor_recoverable(unsigned mhz) {
    auto reconciled = reconcile_selected_monitor();
    if (!reconciled.empty()) return reconciled;
    auto& session = monitor_session_for(model_.selected_adapter_id());
    auto reply = session.tune(mhz);
    if (!platform::MonitorSession::recoverable_control_failure(reply)) return reply;
    reconciled = reconcile_selected_monitor();
    if (!reconciled.empty()) return reconciled;
    reply = session.tune(mhz);
    if (platform::MonitorSession::recoverable_control_failure(reply)) {
        clear_stale_monitor_owner(model_.selected_adapter_id());
        return "Monitor recovery retry failed: " + reply;
    }
    return reply;
}

std::string BaseViewModel::traffic_warning() {
    if (!model_.traffic_monitor_source()) return collection_warning(model::RadioRequirement::Selected);
    return !monitor_owner_.empty() && monitor_owner_ == model_.selected_adapter_id() ? std::string{} :
           collection_warning(model::RadioRequirement::Monitor);
}
std::string BaseViewModel::tune_traffic_channel(unsigned mhz) {
    if (pcap_pinned_frequency()) return "Stop target PCAP to change channel";
    return tune_monitor_recoverable(mhz);
}
platform::MonitorCaptureResult BaseViewModel::acquire_monitor_capture() {
    auto reconciled = reconcile_selected_monitor();
    if (!reconciled.empty()) return {-1, reconciled, false};
    auto& session = monitor_session_for(model_.selected_adapter_id());
    auto result = session.capture();
    if (!result.recoverable) {
        if (result.fd < 0) clear_stale_monitor_owner(model_.selected_adapter_id());
        return result;
    }
    reconciled = reconcile_selected_monitor();
    if (!reconciled.empty()) return {-1, reconciled, false};
    result = session.capture();
    if (result.fd < 0) {
        clear_stale_monitor_owner(model_.selected_adapter_id());
        if (result.recoverable) result.error = "Monitor recovery retry failed: " + result.error;
    }
    return result;
}
bool BaseViewModel::is_dark_mode() const { return model_.dark_mode(); }
model::AppPage BaseViewModel::current_page() const { return model_.current_page(); }
void BaseViewModel::show_dashboard_page() {
    if (model_.current_page() == model::AppPage::WardriveStats) {
        wardrive_stats_progress_->cancel = true;
        wardrive_stats_refresh_pending_ = false;
    }
    if (model_.current_page() == model::AppPage::LanHosts) lan_session_.stop();
    if (model_.current_page() == model::AppPage::LanTools) {
        lan_activity_session_.stop();
        lan_udp_session_.stop();
    }
    bluetooth_evidence_.stop();
    request_attack_stop("Navigation requested");
    stop_evil_portal_and_restore_monitor();
    deauth_entry_ = false;
    csa_entry_ = false;
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    gps_log_.stop();
    wardrive_session_ = false;
    stop_wifi_capture();
    channel_session_ = pwnagotchi_session_ = false;
    pwnagotchi_fox_.reset();
    model_.set_current_page(model::AppPage::Dashboard);
    publish_navigation();
}
void BaseViewModel::show_lan_hosts_page(bool services) {
    lan_offline_ = false;
    lan_archive_partial_ = false;
    lan_archive_label_.clear();
    lan_snapshot_ = lan_session_.snapshot();
    lan_entry_services_ = services;
    lan_interfaces_ = platform::lan::interfaces();
    lan_available_methods_ = platform::lan::available_discovery_methods();
    lan_methods_ &= lan_available_methods_;
    lan_setup_status_.clear();
    lan_cursor_ = 0;
    lan_selected_ip_.clear();
    if (lan_interface_index_ >= lan_interfaces_.size()) lan_interface_index_ = 0;
    model_.set_current_page(model::AppPage::LanHosts);
    publish_navigation();
    const bool has_hosts = !lan_snapshot_.hosts.empty();
    const bool reusable = services ?
        lan_snapshot_.service_scan && (has_hosts || lan_snapshot_.scanning) :
        has_hosts || (!lan_snapshot_.service_scan && lan_snapshot_.scanning);
    const bool cached = !lan_interfaces_.empty() && reusable &&
                lan_scan_interface_ == lan_interfaces_[lan_interface_index_].name + "/" +
                                       lan_interfaces_[lan_interface_index_].address;
    lan_view_ = cached ? (services ? LanView::ServiceResults : LanView::Hosts) :
                         (services ? LanView::ServiceSetup : LanView::Methods);
    if (cached) {
        const auto visible = lan_visible_hosts();
        if (!visible.empty()) lan_cursor_ = visible.front();
    }
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::restart_lan_scan() {
    if (lan_offline_) return;
    lan_session_.stop();
    lan_snapshot_ = lan_session_.snapshot();
    lan_filter_kind_ = LanFilter::All;
    if (lan_view_ == LanView::ServiceResults || lan_view_ == LanView::ServiceSetup)
        lan_view_ = LanView::ServiceSetup;
    else { lan_view_ = LanView::Methods; lan_method_cursor_ = 0; }
    lan_selected_ip_.clear();
    lan_setup_status_.clear();
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::start_lan_scan() {
    if (lan_offline_) return;
    if (lan_interface_index_ >= lan_interfaces_.size()) {
        lan_setup_status_ = "Connect a local IPv4 interface";
        lan_generation_.set(lan_generation_.value() + 1);
        return;
    }
    if (!(lan_methods_ & lan_available_methods_)) {
        lan_setup_status_ = "Check at least one available method";
        lan_generation_.set(lan_generation_.value() + 1);
        return;
    }
    lan_setup_status_.clear();
    lan_filter_kind_ = LanFilter::All;
    lan_scan_interface_ = lan_interfaces_[lan_interface_index_].name + "/" +
                          lan_interfaces_[lan_interface_index_].address;
    lan_created_ = static_cast<std::int64_t>(std::time(nullptr));
    lan_scan_methods_ = lan_methods_;
    lan_session_.start(lan_interfaces_[lan_interface_index_], lan_methods_);
    lan_snapshot_ = lan_session_.snapshot();
    lan_view_ = LanView::Hosts;
    lan_cursor_ = 0;
    lan_selected_ip_.clear();
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::cycle_lan_interface() {
    if (lan_offline_) return;
    const bool service_setup = lan_view_ == LanView::ServiceSetup || lan_view_ == LanView::ServiceResults;
    lan_session_.stop();
    lan_snapshot_ = lan_session_.snapshot();
    lan_selected_ip_.clear();
    lan_interfaces_ = platform::lan::interfaces();
    if (lan_interfaces_.empty()) {
        lan_setup_status_ = "Connect a local IPv4 interface";
    } else {
        lan_interface_index_ = (lan_interface_index_ + 1) % lan_interfaces_.size();
        lan_setup_status_.clear();
    }
    lan_view_ = service_setup ? LanView::ServiceSetup : LanView::Methods;
    lan_filter_kind_ = LanFilter::All;
    lan_filter_value_.clear();
    lan_filter_port_ = 0;
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::show_lan_activity_page() {
    stop_wifi_capture();
    lan_udp_session_.stop();
    lan_offline_ = false;
    lan_activity_snapshot_ = lan_activity_session_.snapshot();
    lan_tools_interfaces_ = platform::lan::interfaces();
    if (lan_tools_interface_index_ >= lan_tools_interfaces_.size()) lan_tools_interface_index_ = 0;
    model_.set_current_page(model::AppPage::LanTools);
    publish_navigation();
    lan_tools_view_ = LanToolsView::Activity;
    lan_tools_cursor_ = lan_activity_snapshot_.events.empty() ? 0 : lan_activity_snapshot_.events.size() - 1;
    lan_tools_message_.clear();
    if (lan_activity_snapshot_.events.empty() && !lan_activity_snapshot_.running)
        lan_tools_toggle();
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
void BaseViewModel::show_lan_udp_page() {
    stop_wifi_capture();
    lan_activity_session_.stop();
    lan_udp_snapshot_ = lan_udp_session_.snapshot();
    lan_tools_interfaces_ = platform::lan::interfaces();
    if (lan_tools_interface_index_ >= lan_tools_interfaces_.size()) lan_tools_interface_index_ = 0;
    model_.set_current_page(model::AppPage::LanTools);
    publish_navigation();
    lan_tools_view_ = LanToolsView::UdpSetup;
    lan_tools_cursor_ = 0;
    lan_tools_message_.clear();
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
void BaseViewModel::lan_tools_cycle_interface() {
    if (lan_activity_snapshot_.running || lan_udp_snapshot_.running || lan_tools_interfaces_.empty()) return;
    lan_tools_interface_index_ = (lan_tools_interface_index_ + 1) % lan_tools_interfaces_.size();
    lan_tools_message_.clear();
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
void BaseViewModel::lan_tools_toggle() {
    if (lan_tools_view_ == LanToolsView::Activity) {
        if (lan_activity_session_.snapshot().running) {
            lan_activity_session_.stop();
            lan_tools_message_ = "Listening paused";
        } else if (const auto* iface = lan_tools_interface(); iface && lan_activity_session_.start(*iface)) {
            lan_tools_message_ = "Listening on " + iface->name;
        } else lan_tools_message_ = "Choose a connected LAN interface";
        lan_activity_snapshot_ = lan_activity_session_.snapshot();
    } else if (lan_tools_view_ == LanToolsView::UdpResults) {
        lan_udp_session_.stop();
        lan_udp_snapshot_ = lan_udp_session_.snapshot();
        lan_tools_view_ = LanToolsView::UdpSetup;
        lan_tools_cursor_ = 0;
    }
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
void BaseViewModel::lan_tools_move(int direction) {
    std::size_t count = 0;
    if (lan_tools_view_ == LanToolsView::Activity) count = lan_activity_snapshot_.events.size();
    else if (lan_tools_view_ == LanToolsView::UdpSetup) count = 4;
    else if (lan_tools_view_ == LanToolsView::UdpResults) count = lan_udp_snapshot_.results.size();
    if (!count) return;
    lan_tools_cursor_ = (lan_tools_cursor_ + count + (direction < 0 ? count - 1 : 1)) % count;
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
void BaseViewModel::lan_tools_select() {
    if (lan_tools_view_ == LanToolsView::Activity) {
        if (lan_tools_cursor_ < lan_activity_snapshot_.events.size()) {
            lan_tools_detail_event_ = lan_activity_snapshot_.events[lan_tools_cursor_];
            lan_tools_view_ = LanToolsView::ActivityDetail;
        }
        else lan_tools_toggle();
    } else if (lan_tools_view_ == LanToolsView::UdpSetup) {
        if (lan_tools_cursor_ < 3) {
            lan_udp_services_ ^= 1u << lan_tools_cursor_;
            lan_tools_message_.clear();
        } else if (!lan_udp_services_) lan_tools_message_ = "Select at least one UDP service";
        else if (const auto* iface = lan_tools_interface();
                 iface && lan_udp_session_.start(*iface, lan_udp_services_)) {
            lan_udp_snapshot_ = lan_udp_session_.snapshot();
            lan_tools_view_ = LanToolsView::UdpResults;
            lan_tools_cursor_ = 0;
            lan_tools_message_.clear();
        } else lan_tools_message_ = "Choose a usable local IPv4 interface";
    } else if (lan_tools_view_ == LanToolsView::UdpResults &&
               lan_tools_cursor_ < lan_udp_snapshot_.results.size())
        lan_tools_view_ = LanToolsView::UdpDetail;
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
void BaseViewModel::lan_tools_back() {
    if (lan_tools_view_ == LanToolsView::ActivityDetail) lan_tools_view_ = LanToolsView::Activity;
    else if (lan_tools_view_ == LanToolsView::UdpDetail) lan_tools_view_ = LanToolsView::UdpResults;
    else if (lan_tools_view_ == LanToolsView::UdpResults) {
        lan_udp_session_.stop();
        lan_udp_snapshot_ = lan_udp_session_.snapshot();
        lan_tools_view_ = LanToolsView::UdpSetup;
        lan_tools_cursor_ = 0;
    } else { show_dashboard_page(); return; }
    lan_tools_generation_.set(lan_tools_generation_.value() + 1);
}
std::vector<std::size_t> BaseViewModel::lan_visible_hosts() const {
    std::vector<std::size_t> result;
    for (std::size_t index = 0; index < lan_snapshot_.hosts.size(); ++index) {
        const auto& host = lan_snapshot_.hosts[index];
        bool match = lan_filter_kind_ == LanFilter::All ||
                     (lan_filter_kind_ == LanFilter::OS && host.os_hint == lan_filter_value_) ||
                     (lan_filter_kind_ == LanFilter::Type && host.device_type == lan_filter_value_);
        if (lan_filter_kind_ == LanFilter::Port)
            match = std::any_of(host.open_ports.begin(), host.open_ports.end(),
                [&](const auto& port) { return port.number == lan_filter_port_; });
        if (match) result.push_back(index);
    }
    return result;
}
std::vector<std::string> BaseViewModel::lan_identity_lines() const {
    if (lan_cursor_ >= lan_snapshot_.hosts.size()) return {};
    const auto& host = lan_snapshot_.hosts[lan_cursor_];
    if (lan_snapshot_.inspecting_identity && lan_snapshot_.identity_ip == host.ip)
        return {"Checking DNS PTR and mDNS...", "Results update when lookup completes"};
    if (!host.identity_checked) return {"Select Enter to resolve names"};
    std::vector<std::string> lines;
    lines.push_back("DNS PTR: " + (host.dns_ptr.empty() ? "No reply" : host.dns_ptr));
    lines.push_back("mDNS PTR: " + (host.mdns_ptr.empty() ? "No reply" : host.mdns_ptr));
    lines.push_back("Advertised services: " + std::to_string(host.advertised_services.size()));
    for (const auto& service : host.advertised_services) lines.push_back(service);
    if (host.dns_ptr.empty() && host.mdns_ptr.empty() && host.advertised_services.empty())
        lines.push_back("Names may be absent or blocked");
    return lines;
}
std::vector<BaseViewModel::LanFilterValue> BaseViewModel::lan_filter_values() const {
    std::vector<LanFilterValue> result;
    if (lan_filter_browse_ == LanFilter::Port) {
        std::map<unsigned, unsigned> counts;
        for (const auto& host : lan_snapshot_.hosts)
            for (const auto& port : host.open_ports) ++counts[port.number];
        for (const auto& [port, count] : counts)
            result.push_back({"TCP " + std::to_string(port) + " " +
                platform::lan::service_name(port), count, port});
    } else {
        std::map<std::string, unsigned> counts;
        for (const auto& host : lan_snapshot_.hosts)
            ++counts[lan_filter_browse_ == LanFilter::OS ? host.os_hint : host.device_type];
        for (const auto& [name, count] : counts) result.push_back({name, count, 0});
    }
    return result;
}
unsigned BaseViewModel::lan_filter_category_count(LanFilter kind) const {
    unsigned count = 0;
    for (const auto& host : lan_snapshot_.hosts) {
        if (kind == LanFilter::All ||
            (kind == LanFilter::OS && host.os_hint != "Inconclusive") ||
            (kind == LanFilter::Type && host.device_type != "Unclassified") ||
            (kind == LanFilter::Port && !host.open_ports.empty())) ++count;
    }
    return count;
}
std::string BaseViewModel::lan_filter_label() const {
    switch (lan_filter_kind_) {
        case LanFilter::OS: return "OS: " + lan_filter_value_;
        case LanFilter::Type: return "Type: " + lan_filter_value_;
        case LanFilter::Port: return "TCP " + std::to_string(lan_filter_port_);
        default: return "";
    }
}
void BaseViewModel::lan_begin_filter() {
    if (lan_view_ != LanView::Hosts && lan_view_ != LanView::ServiceResults) return;
    lan_filter_return_view_ = lan_view_;
    lan_view_ = LanView::FilterCategories;
    lan_filter_cursor_ = 0;
    lan_generation_.set(lan_generation_.value() + 1);
}
std::string BaseViewModel::save_lan_session() {
    if (lan_offline_) return "Offline evidence is already saved";
    platform::evidence::LanSession session;
    if (lan_interface_index_ >= lan_interfaces_.size()) return "No LAN interface selected";
    session.created = lan_created_ ? lan_created_ : static_cast<std::int64_t>(std::time(nullptr));
    session.interface = lan_interfaces_[lan_interface_index_];
    session.methods = lan_scan_methods_;
    session.snapshot = lan_session_.snapshot();
    std::string name, error;
    if (!platform::evidence::save_lan(session, name, error)) return error;
    return "LAN session saved";
}
void BaseViewModel::lan_move(int direction) {
    std::size_t count = 0;
    std::size_t* cursor = nullptr;
    if (lan_view_ == LanView::Methods) {
        count = 4; cursor = &lan_method_cursor_;
    } else if (lan_view_ == LanView::ServiceSetup) {
        count = 2; cursor = &lan_service_cursor_;
    } else if (lan_view_ == LanView::PortSetup) {
        count = 4; cursor = &lan_port_setup_cursor_;
    } else if (lan_view_ == LanView::Hosts || lan_view_ == LanView::ServiceResults) {
        const auto visible = lan_visible_hosts();
        if (visible.empty()) return;
        const auto found = std::find(visible.begin(), visible.end(), lan_cursor_);
        const auto position = found == visible.end() ? 0u :
            static_cast<unsigned>(found - visible.begin());
        lan_cursor_ = visible[(position + visible.size() +
            (direction < 0 ? visible.size() - 1 : 1)) % visible.size()];
        lan_selected_ip_ = lan_snapshot_.hosts[lan_cursor_].ip;
        lan_generation_.set(lan_generation_.value() + 1);
        return;
    } else if (lan_view_ == LanView::FilterCategories) {
        count = 4; cursor = &lan_filter_cursor_;
    } else if (lan_view_ == LanView::FilterValues) {
        count = lan_filter_values().size(); cursor = &lan_filter_cursor_;
    } else if (lan_view_ == LanView::ServiceDetail) {
        count = lan_snapshot_.service_lines.size(); cursor = &lan_service_detail_scroll_;
    } else if (lan_view_ == LanView::Identity) {
        count = lan_identity_lines().size(); cursor = &lan_identity_scroll_;
    } else if (lan_view_ == LanView::Actions) {
        count = lan_offline_ ? 4 : 5; cursor = &lan_action_cursor_;
    } else if (lan_view_ == LanView::Ports && lan_cursor_ < lan_snapshot_.hosts.size()) {
        count = lan_snapshot_.hosts[lan_cursor_].open_ports.size(); cursor = &lan_port_cursor_;
    }
    if (!cursor || !count) return;
    *cursor = (*cursor + count + (direction < 0 ? count - 1 : 1)) % count;
    if (lan_view_ == LanView::Hosts || lan_view_ == LanView::ServiceResults)
        lan_selected_ip_ = lan_snapshot_.hosts[*cursor].ip;
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::lan_select() {
    if (lan_view_ == LanView::Methods) {
        if (lan_method_cursor_ == 3) start_lan_scan();
        else {
            static constexpr unsigned bits[] = {platform::lan::Arp, platform::lan::Icmp, platform::lan::Tcp};
            const auto bit = bits[lan_method_cursor_];
            if (lan_available_methods_ & bit) {
                lan_methods_ ^= bit;
                lan_setup_status_.clear();
            } else lan_setup_status_ = "This method is unavailable here";
        }
    } else if (lan_view_ == LanView::ServiceSetup) {
        if (lan_service_cursor_ == 1) {
            lan_view_ = LanView::ServiceEditor;
            lan_port_error_.clear();
        } else if (lan_interface_index_ < lan_interfaces_.size() &&
                   lan_session_.start_services(lan_interfaces_[lan_interface_index_],
                       platform::lan::important_ports(), "Important services")) {
            lan_created_ = static_cast<std::int64_t>(std::time(nullptr));
            lan_scan_methods_ = 0;
            lan_filter_kind_ = LanFilter::All;
            lan_scan_interface_ = lan_interfaces_[lan_interface_index_].name + "/" +
                                  lan_interfaces_[lan_interface_index_].address;
            lan_snapshot_ = lan_session_.snapshot();
            lan_view_ = LanView::ServiceResults;
            lan_cursor_ = 0;
            lan_selected_ip_.clear();
            lan_port_error_.clear();
        } else lan_port_error_ = "Connect a usable local IPv4 link";
    } else if (lan_view_ == LanView::Hosts || lan_view_ == LanView::ServiceResults) {
        const auto visible = lan_visible_hosts();
        if (std::find(visible.begin(), visible.end(), lan_cursor_) == visible.end()) return;
        lan_selected_ip_ = lan_snapshot_.hosts[lan_cursor_].ip;
        lan_action_cursor_ = 0;
        lan_view_ = LanView::Actions;
    } else if (lan_view_ == LanView::FilterCategories) {
        if (lan_filter_cursor_ == 0) {
            lan_filter_kind_ = LanFilter::All;
            lan_filter_value_.clear();
            lan_filter_port_ = 0;
            lan_view_ = lan_filter_return_view_;
        } else {
            lan_filter_browse_ = lan_filter_cursor_ == 1 ? LanFilter::OS :
                                 lan_filter_cursor_ == 2 ? LanFilter::Type : LanFilter::Port;
            lan_filter_cursor_ = 0;
            lan_view_ = LanView::FilterValues;
        }
    } else if (lan_view_ == LanView::FilterValues) {
        const auto options = lan_filter_values();
        if (lan_filter_cursor_ >= options.size()) return;
        lan_filter_kind_ = lan_filter_browse_;
        lan_filter_value_ = options[lan_filter_cursor_].label;
        lan_filter_port_ = options[lan_filter_cursor_].port;
        const auto visible = lan_visible_hosts();
        lan_cursor_ = visible.empty() ? 0 : visible.front();
        lan_selected_ip_ = visible.empty() ? "" : lan_snapshot_.hosts[lan_cursor_].ip;
        lan_view_ = lan_filter_return_view_;
    } else if (lan_view_ == LanView::Ports) {
        if (lan_offline_) return;
        if (lan_cursor_ >= lan_snapshot_.hosts.size() ||
            lan_port_cursor_ >= lan_snapshot_.hosts[lan_cursor_].open_ports.size()) return;
        const auto port = lan_snapshot_.hosts[lan_cursor_].open_ports[lan_port_cursor_].number;
        if (lan_session_.inspect_service(lan_selected_ip_, port)) {
            lan_snapshot_ = lan_session_.snapshot();
            lan_service_detail_scroll_ = 0;
            lan_view_ = LanView::ServiceDetail;
        }
    } else if (lan_view_ == LanView::ServiceDetail) {
        if (lan_offline_) return;
        if (lan_session_.inspect_service(lan_selected_ip_, lan_snapshot_.inspecting_port)) {
            lan_snapshot_ = lan_session_.snapshot();
            lan_service_detail_scroll_ = 0;
        }
    } else if (lan_view_ == LanView::Identity) {
        if (lan_offline_) return;
        if (lan_session_.inspect_identity(lan_selected_ip_)) {
            lan_snapshot_ = lan_session_.snapshot();
            lan_identity_scroll_ = 0;
        }
    } else if (lan_view_ == LanView::Actions) {
        const auto index = lan_offline_ && lan_action_cursor_ ? lan_action_cursor_ + 1 : lan_action_cursor_;
        lan_view_ = index == 0 ? LanView::Information :
                    index == 1 ? LanView::PortSetup :
                    index == 2 ? LanView::Ports :
                    index == 3 ? LanView::Fingerprint : LanView::Identity;
        if (lan_view_ == LanView::PortSetup) { lan_port_setup_cursor_ = 0; lan_port_error_.clear(); }
        if (lan_view_ == LanView::Identity) {
            lan_identity_scroll_ = 0;
            if (lan_cursor_ < lan_snapshot_.hosts.size() &&
                !lan_snapshot_.hosts[lan_cursor_].identity_checked &&
                !lan_offline_ && lan_session_.inspect_identity(lan_selected_ip_))
                lan_snapshot_ = lan_session_.snapshot();
        }
        lan_port_cursor_ = 0;
    } else if (lan_view_ == LanView::PortSetup) {
        if (lan_offline_) return;
        if (lan_port_setup_cursor_ == 3) {
            lan_view_ = LanView::PortEditor;
            lan_port_error_.clear();
        } else {
            std::vector<unsigned> ports;
            std::string scope;
            if (lan_port_setup_cursor_ == 0) {
                ports = platform::lan::important_ports(); scope = "Important services";
            } else {
                const unsigned limit = lan_port_setup_cursor_ == 1 ? 1024 : 65535;
                ports.reserve(limit);
                for (unsigned port = 1; port <= limit; ++port) ports.push_back(port);
                scope = lan_port_setup_cursor_ == 1 ? "First 1024 TCP" : "All TCP ports";
            }
            if (lan_session_.inspect(lan_selected_ip_, std::move(ports), std::move(scope))) {
                lan_snapshot_ = lan_session_.snapshot();
                lan_view_ = LanView::Ports;
                lan_port_cursor_ = 0;
            } else lan_port_error_ = "Could not start port probe";
        }
    }
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::lan_port_key(uint32_t key) {
    if (lan_view_ != LanView::PortEditor && lan_view_ != LanView::ServiceEditor) return;
    if (key == LV_KEY_ESC) {
        lan_view_ = lan_view_ == LanView::ServiceEditor ? LanView::ServiceSetup : LanView::PortSetup;
        lan_port_error_.clear();
    } else if (key == LV_KEY_ENTER) {
        std::string error;
        auto ports = platform::lan::parse_custom_ports(lan_custom_ports_, error);
        if (!error.empty()) lan_port_error_ = std::move(error);
        else if (lan_view_ == LanView::ServiceEditor) {
            if (lan_interface_index_ < lan_interfaces_.size() &&
                lan_session_.start_services(lan_interfaces_[lan_interface_index_],
                    std::move(ports), "Custom TCP: " + lan_custom_ports_)) {
                lan_created_ = static_cast<std::int64_t>(std::time(nullptr));
                lan_scan_methods_ = 0;
                lan_filter_kind_ = LanFilter::All;
                lan_scan_interface_ = lan_interfaces_[lan_interface_index_].name + "/" +
                                      lan_interfaces_[lan_interface_index_].address;
                lan_snapshot_ = lan_session_.snapshot();
                lan_view_ = LanView::ServiceResults;
                lan_cursor_ = 0;
                lan_selected_ip_.clear();
                lan_port_error_.clear();
            } else lan_port_error_ = "Connect a usable local IPv4 link";
        } else if (lan_session_.inspect(lan_selected_ip_, std::move(ports),
                                        "Custom TCP: " + lan_custom_ports_)) {
            lan_snapshot_ = lan_session_.snapshot();
            lan_view_ = LanView::Ports;
            lan_port_cursor_ = 0;
            lan_port_error_.clear();
        } else lan_port_error_ = "Could not start port probe";
    } else if (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL) {
        if (!lan_custom_ports_.empty()) lan_custom_ports_.pop_back();
        lan_port_error_.clear();
    } else if (((key >= '0' && key <= '9') || key == ',' || key == ' ') &&
               lan_custom_ports_.size() < 160) {
        lan_custom_ports_.push_back(static_cast<char>(key));
        lan_port_error_.clear();
    }
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::lan_back() {
    if (lan_offline_ && (lan_view_ == LanView::Hosts || lan_view_ == LanView::ServiceResults)) {
        lan_offline_ = false;
        show_evidence_files_page(platform::evidence::Kind::Lan);
        return;
    }
    if (lan_view_ == LanView::Methods) {
        if (!lan_entry_services_ && !lan_snapshot_.hosts.empty() && lan_scan_interface_ ==
            (lan_interface() ? lan_interface()->name + "/" + lan_interface()->address : ""))
            lan_view_ = LanView::Hosts;
        else show_dashboard_page();
    } else if (lan_view_ == LanView::Hosts) show_dashboard_page();
    else if (lan_view_ == LanView::FilterCategories) lan_view_ = lan_filter_return_view_;
    else if (lan_view_ == LanView::FilterValues) {
        lan_view_ = LanView::FilterCategories;
        lan_filter_cursor_ = static_cast<std::size_t>(lan_filter_browse_);
    }
    else if (lan_view_ == LanView::ServiceSetup) show_dashboard_page();
    else if (lan_view_ == LanView::ServiceEditor) lan_view_ = LanView::ServiceSetup;
    else if (lan_view_ == LanView::ServiceResults) show_dashboard_page();
    else if (lan_view_ == LanView::Actions)
        lan_view_ = lan_offline_ ? LanView::Hosts :
                    lan_entry_services_ ? LanView::ServiceResults : LanView::Hosts;
    else if (lan_view_ == LanView::PortEditor) lan_view_ = LanView::PortSetup;
    else if (lan_view_ == LanView::ServiceDetail) lan_view_ = LanView::Ports;
    else if (lan_view_ == LanView::Identity) lan_view_ = LanView::Actions;
    else if (lan_view_ == LanView::Ports) {
        if (lan_snapshot_.probing_ports) {
            lan_session_.cancel_ports();
            lan_snapshot_ = lan_session_.snapshot();
        }
        lan_view_ = LanView::Actions;
    }
    else lan_view_ = LanView::Actions;
    lan_generation_.set(lan_generation_.value() + 1);
}
void BaseViewModel::show_diagnostics_page() {
    stop_wifi_capture();
    refresh_diagnostics();
    model_.set_current_page(model::AppPage::Diagnostics);
    publish_navigation();
}
void BaseViewModel::show_updates_page() {
    stop_wifi_capture();
    model_.set_current_page(model::AppPage::Updates);
    publish_navigation();
    check_updates();
}
void BaseViewModel::show_c5_firmware_page() {
    stop_wifi_capture();
    model_.set_current_page(model::AppPage::C5Firmware);
    publish_navigation();
    c5_confirm_ = false;
    c5_progress_.clear();
    if (!c5_job_.valid()) {
        c5_progress_job_ = false;
        c5_result_ = {"checking", "Looking for saved firmware..."};
        const std::string target = c5_lilygo_ ? "lilygo-t-dongle-c5" : "jcmk-c5-wardriver";
        c5_job_ = std::async(std::launch::async, [target] { return platform::c5firmware::run("status", target); });
    }
    c5_generation_.set(c5_generation_.value() + 1);
}
std::string BaseViewModel::c5_port() const {
    return c5_result_.ports.empty() ? "No USB serial port" :
        c5_result_.ports[std::min(c5_port_cursor_, c5_result_.ports.size() - 1)];
}
std::string BaseViewModel::c5_version() const {
    return c5_result_.cached.empty() ? "None saved" :
        c5_result_.cached[std::min(c5_version_cursor_, c5_result_.cached.size() - 1)];
}
void BaseViewModel::c5_check() {
    if (c5_job_.valid()) return;
    c5_confirm_ = false;
    c5_progress_.clear();
    c5_progress_job_ = false;
    c5_result_.message = "Checking latest release...";
    const std::string target = c5_lilygo_ ? "lilygo-t-dongle-c5" : "jcmk-c5-wardriver";
    c5_job_ = std::async(std::launch::async, [target] { return platform::c5firmware::run("check", target); });
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_refresh() {
    if (c5_job_.valid()) return;
    c5_confirm_ = false;
    c5_progress_.clear();
    c5_progress_job_ = false;
    c5_result_.message = "Refreshing saved releases and USB ports...";
    const std::string target = c5_lilygo_ ? "lilygo-t-dongle-c5" : "jcmk-c5-wardriver";
    c5_job_ = std::async(std::launch::async, [target] { return platform::c5firmware::run("status", target); });
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_download() {
    if (c5_job_.valid()) return;
    c5_confirm_ = false;
    c5_progress_.clear();
    c5_progress_job_ = true;
    c5_result_.message = "Downloading verified firmware...";
    const std::string target = c5_lilygo_ ? "lilygo-t-dongle-c5" : "jcmk-c5-wardriver";
    c5_job_ = std::async(std::launch::async, [target] {
        auto outcome = platform::c5firmware::run("download", target);
        if (outcome.state != "error") {
            auto inventory = platform::c5firmware::run("status", target);
            outcome.cached = std::move(inventory.cached);
            outcome.ports = std::move(inventory.ports);
        }
        return outcome;
    });
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_cycle_target() {
    if (c5_job_.valid()) return;
    c5_lilygo_ = !c5_lilygo_;
    c5_version_cursor_ = 0;
    c5_confirm_ = false;
    show_c5_firmware_page();
}
void BaseViewModel::c5_cycle_port() {
    if (c5_job_.valid() || c5_result_.ports.empty()) return;
    c5_port_cursor_ = (c5_port_cursor_ + 1) % c5_result_.ports.size();
    c5_confirm_ = false;
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_cycle_version() {
    if (c5_job_.valid() || c5_result_.cached.empty()) return;
    c5_version_cursor_ = (c5_version_cursor_ + 1) % c5_result_.cached.size();
    c5_confirm_ = false;
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_toggle_mode() {
    if (c5_job_.valid()) return;
    c5_full_ = !c5_full_;
    c5_confirm_ = false;
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_cancel_confirm() {
    c5_confirm_ = false;
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::c5_enter() {
    if (c5_job_.valid()) return;
    if (c5_result_.cached.empty() || c5_result_.ports.empty()) {
        c5_result_.message = c5_result_.cached.empty() ? "Download firmware first." :
            "Connect C5 via USB, then press R.";
        c5_generation_.set(c5_generation_.value() + 1);
        return;
    }
    if (!c5_confirm_) {
        c5_confirm_ = true;
        c5_generation_.set(c5_generation_.value() + 1);
        return;
    }
}
void BaseViewModel::c5_confirm_flash() {
    if (c5_job_.valid() || !c5_confirm_) return;
    c5_confirm_ = false;
    c5_progress_.clear();
    c5_progress_job_ = true;
    c5_result_.message = "Flashing. Do not disconnect the C5...";
    const std::string target = c5_lilygo_ ? "lilygo-t-dongle-c5" : "jcmk-c5-wardriver";
    const auto version = c5_version();
    const auto port = c5_port();
    const std::string mode = c5_full_ ? "full" : "app";
    c5_job_ = std::async(std::launch::async, [target, version, port, mode] {
        auto outcome = platform::c5firmware::run("flash", target, version, port, mode);
        auto inventory = platform::c5firmware::run("status", target);
        outcome.cached = std::move(inventory.cached);
        outcome.ports = std::move(inventory.ports);
        return outcome;
    });
    c5_generation_.set(c5_generation_.value() + 1);
}
void BaseViewModel::check_updates() {
    if (update_job_.valid()) return;
    update_note_offset_ = 0;
    update_result_ = {"checking", {}, {}, "Checking AppStore...", {}};
    update_generation_.set(update_generation_.value() + 1);
    try { update_job_ = std::async(std::launch::async, platform::update::check); }
    catch (const std::system_error&) { update_result_ = {"error", {}, {}, "Could not start update check", {}}; }
}
void BaseViewModel::move_update_notes(int direction) {
    if (direction > 0 && update_note_offset_ + 1 < update_result_.notes.size()) ++update_note_offset_;
    if (direction < 0 && update_note_offset_) --update_note_offset_;
    update_generation_.set(update_generation_.value() + 1);
}
std::string BaseViewModel::update_notes_window() const {
    if (update_result_.notes.empty()) return "No release notes available.";
    return "Release notes " + std::to_string(update_note_offset_ + 1) + "/" +
        std::to_string(update_result_.notes.size()) + "\n" + update_result_.notes[update_note_offset_];
}
void BaseViewModel::show_adapters_page() {
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    gps_log_.stop();
    wardrive_session_ = false;
    stop_wifi_capture();
    refresh_adapters();
    model_.set_current_page(model::AppPage::Adapters);
    publish_navigation();
}
void BaseViewModel::show_wifi_scan_page() {
    if (wifi_scan_running_) stop_wifi_capture();
    station_inventory_entry_ = false;
    deauth_entry_ = false;
    csa_entry_ = false;
    raw_session_ = false;
    remote_session_ = false;
    pineapple_session_ = false;
    wifi_view_ = 0;
    wifi_scan_details_expanded_ = false;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    if (wifi_networks_.empty()) start_wifi_scan();
    else { wifi_scan_error_.clear(); publish_wifi_scan(); }
}
void BaseViewModel::show_deauth_page() {
    csa_entry_ = false;
    raw_session_ = false;
    remote_session_ = false;
    pineapple_session_ = false;
    deauth_entry_ = true;
    deauth_message_ = "Choose an access point";
    wifi_view_ = 16;
    wifi_scan_details_expanded_ = true;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    // A populated inventory is a static target list: do not resume capture merely
    // because the user opened an attack. Empty inventories still need discovery.
    if (platform::wireless::should_start_deauth_discovery(wifi_scan_running_, wifi_networks_.empty()))
        start_wifi_scan(true);
}

void BaseViewModel::open_deauth_targets() {
    if (wifi_scan_detail_index_ >= wifi_networks_.size()) return;
    const auto& clients = wifi_networks_[wifi_scan_detail_index_].clients;
    deauth_station_macs_.clear();
    deauth_station_macs_.reserve(clients.size());
    for (const auto& client : clients) deauth_station_macs_.push_back(client.mac);
    deauth_selected_.assign(deauth_station_macs_.size(), false);
    deauth_target_cursor_ = 0;
    deauth_plan_ = {};
    deauth_sent_ = false;
    deauth_from_station_ = false;
    deauth_message_ = clients.empty() ? "No stations observed; broadcast remains available" :
                                      "Select stations or choose an AP-wide scope";
    wifi_view_ = 17;
    wifi_scan_details_expanded_ = true;
}

void BaseViewModel::prepare_deauth(platform::wireless::DeauthScope scope, std::size_t station) {
    if (wifi_scan_detail_index_ >= wifi_networks_.size()) return;
    const auto& ap = wifi_networks_[wifi_scan_detail_index_];
    std::vector<std::string> observed = deauth_station_macs_;
    auto selected = deauth_selected_;
    deauth_from_station_ = station != static_cast<std::size_t>(-1);
    if (deauth_from_station_) {
        observed.clear();
        for (const auto& client : ap.clients) observed.push_back(client.mac);
        selected.assign(observed.size(), false);
        if (station < selected.size()) selected[station] = true;
        scope = platform::wireless::DeauthScope::SelectedStations;
    }
    deauth_scope_ = scope;
    deauth_plan_ = platform::wireless::build_deauth_plan(ap.bssid, observed, selected, scope, 16);
    deauth_sent_ = false;
    if (!deauth_plan_.error.empty()) { deauth_message_ = deauth_plan_.error; publish_wifi_scan(); return; }
    deauth_message_ = "Authorized networks only. Enter starts bounded 3-round bursts; Esc stops.";
    wifi_view_ = 18;
    wifi_scan_details_expanded_ = true;
    publish_wifi_scan();
}

void BaseViewModel::execute_deauth() {
    if (deauth_sent_) { wifi_view_ = deauth_from_station_ ? 5 : 17; publish_wifi_scan(); return; }
    if (attack_kind_ != AttackKind::None || wifi_scan_detail_index_ >= wifi_networks_.size() ||
        deauth_plan_.targets.empty()) return;
    const auto warning = collection_warning(model::RadioRequirement::Monitor);
    if (!warning.empty()) { deauth_message_ = warning; publish_wifi_scan(); return; }
    const auto mhz = static_cast<unsigned>(wifi_networks_[wifi_scan_detail_index_].frequency_mhz);
    if (!mhz) { deauth_message_ = "AP channel unavailable"; publish_wifi_scan(); return; }
    if (pcap_pinned_frequency() && pcap_pinned_frequency() != mhz) {
        deauth_message_ = "Stop target PCAP to change channel"; publish_wifi_scan(); return;
    }
    if (wifi_hop_job_.valid()) {
        deauth_message_ = "Wait for channel change to finish";
        publish_wifi_scan();
        return;
    }
    attack_kind_ = AttackKind::Deauth;
    ++attack_session_epoch_;
    attack_state_ = AttackState::Starting;
    attack_terminal_state_ = AttackState::Stopped;
    attack_adapter_id_ = model_.selected_adapter_id();
    attack_interface_name_.clear();
    attack_monitor_identity_ = {};
    for (const auto& adapter : adapters_)
        if (adapter.stable_id == attack_adapter_id_) {
            attack_interface_name_ = adapter.interface_name;
            attack_monitor_identity_ = monitor_identity(adapter, true);
        }
    attack_monitor_app_owned_ = active_monitor_ids_.count(attack_adapter_id_) != 0;
    attack_deauth_bssid_ = deauth_plan_.bssid;
    attack_deauth_targets_ = deauth_plan_.targets;
    attack_csa_targets_.clear();
    attack_target_index_ = 0;
    attack_accepted_ = 0;
    attack_granted_seconds_ = 300;
    attack_granted_frames_ = platform::kMaxAttackFrames;
    attack_started_tick_ = lv_tick_get();
    attack_last_burst_tick_ = attack_started_tick_;
    attack_detail_.clear();
    deauth_message_ = attack_progress();
    launch_attack_start(mhz);
    publish_wifi_scan();
}

void BaseViewModel::open_handshake_targets() {
    if (wifi_scan_detail_index_ >= wifi_networks_.size()) return;
    if (wifi_scan_running_) stop_wifi_capture();
    if (wifi_scan_detail_index_ >= wifi_networks_.size()) return;
    const auto& ap = wifi_networks_[wifi_scan_detail_index_];
    handshake_security_eligible_ = ap.security_info.handshake_capture_eligible;
    auto frozen_bssid = ap.bssid;
    std::transform(frozen_bssid.begin(), frozen_bssid.end(), frozen_bssid.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    handshake_targets_.clear();
    std::set<std::string> seen_stations;
    for (auto target : ap.clients) {
        std::transform(target.mac.begin(), target.mac.end(), target.mac.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (platform::wireless::valid_unicast_mac(target.mac) && target.mac != frozen_bssid &&
            seen_stations.insert(target.mac).second)
            handshake_targets_.push_back(std::move(target));
    }
    handshake_selected_.assign(handshake_targets_.size(), false);
    handshake_session_targets_.clear();
    handshake_ap_ssid_ = ap.ssid;
    handshake_ap_bssid_ = frozen_bssid;
    handshake_ap_security_ = ap.security;
    handshake_frequency_mhz_ = ap.frequency_mhz;
    handshake_channel_ = ap.channel;
    handshake_cursor_ = 0;
    handshake_active_index_ = handshake_pending_index_ = 0;
    handshake_finished_ = false;
    handshake_switch_pending_ = false;
    handshake_completed_station_.clear();
    if (!handshake_security_eligible_) {
        handshake_targets_.clear();
        handshake_message_ = "Handshake capture requires valid WPA/RSN security";
    } else handshake_message_ = handshake_targets_.empty() ?
        "No clients observed; broadcast is available" :
        "Toggle stations, then choose selected or broadcast";
    wifi_view_ = 24;
    wifi_scan_details_expanded_ = true;
    publish_wifi_scan();
}

void BaseViewModel::prepare_handshake(bool broadcast) {
    if (!handshake_security_eligible_) return;
    handshake_session_targets_.clear();
    if (broadcast) {
        platform::wireless::WifiNetwork::Client target;
        target.mac = "ff:ff:ff:ff:ff:ff";
        target.vendor = "All clients";
        handshake_session_targets_.push_back(std::move(target));
    } else {
        for (std::size_t i = 0; i < handshake_targets_.size(); ++i)
            if (handshake_selected_[i]) handshake_session_targets_.push_back(handshake_targets_[i]);
    }
    if (handshake_session_targets_.empty()) {
        handshake_message_ = "Select at least one station first";
        publish_wifi_scan();
        return;
    }
    const auto& target = handshake_session_targets_.front();
    pcap_capture_.reset_summary();
    handshake_active_index_ = 0;
    handshake_pending_index_ = 0;
    handshake_station_ = target.mac;
    handshake_station_vendor_ = target.vendor;
    handshake_station_evidence_ = broadcast ? "AP-wide destination; all associated clients may disconnect" :
        std::to_string(target.frames) + " frames" +
        (target.has_rssi ? ", " + std::to_string(target.rssi) + " dBm" : ", RSSI unknown");
    handshake_finished_ = false;
    handshake_completed_station_.clear();
    handshake_message_ = broadcast ?
        "Broadcast deauth can disconnect all AP clients. Enter starts bounded capture; Esc cancels." :
        "Enter starts AP-wide capture and bounded deauth of selected stations; Esc cancels.";
    wifi_view_ = 25;
    wifi_scan_details_expanded_ = true;
    publish_wifi_scan();
}

void BaseViewModel::execute_handshake() {
    if (handshake_finished_) { wifi_view_ = 4; publish_wifi_scan(); return; }
    if (attack_kind_ == AttackKind::Handshake) {
        if (attack_state_ == AttackState::WaitingRearm && !attack_job_.valid()) launch_handshake_rearm();
        return;
    }
    if (!handshake_security_eligible_) {
        handshake_message_ = "Handshake capture requires valid WPA/RSN security";
        publish_wifi_scan();
        return;
    }
    if (attack_kind_ != AttackKind::None || handshake_ap_bssid_.empty() || handshake_session_targets_.empty()) return;
    const auto warning = collection_warning(model::RadioRequirement::Monitor);
    if (!warning.empty()) { handshake_message_ = warning; publish_wifi_scan(); return; }
    if (pcap_storage_busy()) {
        handshake_message_ = "Wait for PCAP USB operation to finish"; publish_wifi_scan(); return;
    }
    if (handshake_frequency_mhz_ <= 0) { handshake_message_ = "AP channel unavailable"; publish_wifi_scan(); return; }
    if (pcap_capture_.active()) { handshake_message_ = "Stop the current PCAP capture first"; publish_wifi_scan(); return; }
    if (wifi_hop_job_.valid()) { handshake_message_ = "Wait for channel change to finish"; publish_wifi_scan(); return; }
    attack_kind_ = AttackKind::Handshake;
    ++attack_session_epoch_;
    attack_state_ = AttackState::Starting;
    attack_terminal_state_ = AttackState::Stopped;
    attack_adapter_id_ = model_.selected_adapter_id();
    attack_interface_name_.clear();
    attack_monitor_identity_ = {};
    for (const auto& adapter : adapters_)
        if (adapter.stable_id == attack_adapter_id_) {
            attack_interface_name_ = adapter.interface_name;
            attack_monitor_identity_ = monitor_identity(adapter, true);
        }
    attack_monitor_app_owned_ = active_monitor_ids_.count(attack_adapter_id_) != 0;
    attack_deauth_bssid_ = handshake_ap_bssid_;
    attack_deauth_targets_.clear();
    for (const auto& target : handshake_session_targets_) attack_deauth_targets_.push_back(target.mac);
    attack_csa_targets_.clear();
    attack_target_index_ = 0;
    handshake_switch_pending_ = false;
    handshake_grant_active_ = false;
    attack_accepted_ = 0;
    attack_arm_accepted_ = 0;
    attack_granted_seconds_ = 120;
    attack_granted_frames_ = platform::kHandshakeAttackFrames;
    attack_started_tick_ = lv_tick_get();
    attack_last_burst_tick_ = attack_started_tick_;
    attack_detail_.clear();
    handshake_message_ = attack_progress();
    launch_attack_start(static_cast<unsigned>(handshake_frequency_mhz_));
    publish_wifi_scan();
}

void BaseViewModel::request_handshake_switch(int direction) {
    if (attack_kind_ != AttackKind::Handshake || wifi_view_ != 25) return;
    if (handshake_session_targets_.size() <= 1) return;
    if (attack_state_ != AttackState::Running && attack_state_ != AttackState::Pausing &&
        attack_state_ != AttackState::WaitingRearm) return;
    const auto count = handshake_session_targets_.size();
    const auto base = handshake_switch_pending_ ? handshake_pending_index_ : handshake_active_index_;
    handshake_pending_index_ = direction < 0 ? (base + count - 1) % count : (base + 1) % count;
    handshake_switch_pending_ = true;
    attack_detail_ = "SWITCHING -> " + std::to_string(handshake_pending_index_ + 1) + "/" +
                     std::to_string(count) + " after current burst";
    handshake_message_ = attack_progress();
    if (attack_state_ == AttackState::WaitingRearm && !attack_job_.valid()) apply_handshake_switch();
    publish_wifi_scan();
}

void BaseViewModel::apply_handshake_switch() {
    if (!handshake_switch_pending_ || attack_kind_ != AttackKind::Handshake ||
        (attack_state_ != AttackState::Running && attack_state_ != AttackState::WaitingRearm) ||
        handshake_pending_index_ >= handshake_session_targets_.size()) return;
    if (handshake_pending_index_ == handshake_active_index_) {
        handshake_switch_pending_ = false;
        attack_detail_ = "Target unchanged";
        return;
    }
    const auto before = pcap_capture_.handshake_target_summary();
    if (before.complete) { handshake_switch_pending_ = false; return; }
    const auto target_index = handshake_pending_index_;
    const auto& target = handshake_session_targets_[target_index];
    if (!pcap_capture_.switch_handshake_target(target.mac)) {
        handshake_switch_pending_ = false;
        if (pcap_capture_.handshake_complete()) return;
        request_attack_stop("Handshake target switch failed");
        attack_terminal_state_ = AttackState::Error;
        return;
    }
    handshake_active_index_ = target_index;
    handshake_station_ = target.mac;
    handshake_station_vendor_ = target.vendor;
    handshake_station_evidence_ = std::to_string(target.frames) + " frames" +
        (target.has_rssi ? ", " + std::to_string(target.rssi) + " dBm" : ", RSSI unknown");
    attack_target_index_ = target_index;
    handshake_switch_pending_ = false;
    attack_detail_ = "Switched to station " + std::to_string(handshake_active_index_ + 1) + "/" +
                     std::to_string(handshake_session_targets_.size());
    handshake_message_ = attack_progress();
}

void BaseViewModel::show_csa_page() {
    deauth_entry_ = false;
    csa_entry_ = false;
    raw_session_ = false;
    remote_session_ = false;
    pineapple_session_ = false;
    csa_entry_ = true;
    csa_from_operations_ = false;
    csa_cursor_ = 0;
    csa_selected_.assign(wifi_networks_.size(), false);
    csa_plan_ = {};
    csa_sent_ = false;
    wifi_scan_error_.clear();
    csa_message_ = wifi_networks_.empty() ? "Listening for access points..." :
                                             "Select access points or choose all observed";
    wifi_view_ = 19;
    wifi_scan_details_expanded_ = true;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    if (platform::wireless::should_start_deauth_discovery(wifi_scan_running_, wifi_networks_.empty()))
        start_wifi_scan(true);
}

void BaseViewModel::prepare_csa(bool all_observed) {
    std::vector<platform::wireless::CsaCandidate> candidates;
    candidates.reserve(wifi_networks_.size());
    for (const auto& ap : wifi_networks_) {
        candidates.push_back({ap.bssid, ap.beacon_ssid_hidden ? "" :
                              ap.raw_ssid.empty() && ap.ssid != "[hidden/unknown]" ? ap.ssid : ap.raw_ssid,
                              static_cast<unsigned>(std::max(0, ap.frequency_mhz)),
                              static_cast<unsigned>(std::max(0, ap.channel)),
                              ap.beacon_interval, ap.capability});
    }
    csa_plan_ = platform::wireless::build_csa_plan(candidates, csa_selected_, all_observed,
                                                    wifi_frequencies_, lv_tick_get(), 16);
    csa_sent_ = false;
    if (!csa_plan_.error.empty()) { csa_message_ = csa_plan_.error; publish_wifi_scan(); return; }
    if (wifi_scan_running_) stop_wifi_capture();
    csa_cursor_ = 0;
    csa_message_ = "Authorized networks only. Enter starts bounded 3-round bursts; Esc stops.";
    wifi_view_ = 20;
    wifi_scan_details_expanded_ = true;
    publish_wifi_scan();
}

void BaseViewModel::prepare_csa_target() {
    if (wifi_scan_detail_index_ >= wifi_networks_.size()) return;
    csa_selected_.assign(wifi_networks_.size(), false);
    csa_selected_[wifi_scan_detail_index_] = true;
    csa_from_operations_ = true;
    prepare_csa(false);
    if (!csa_plan_.error.empty()) {
        wifi_scan_error_ = csa_plan_.error;
        csa_from_operations_ = false;
    } else {
        wifi_scan_error_.clear();
    }
}

void BaseViewModel::execute_csa() {
    if (csa_sent_) { wifi_view_ = csa_from_operations_ ? 4 : 19; publish_wifi_scan(); return; }
    if (attack_kind_ != AttackKind::None || csa_plan_.targets.empty()) return;
    const auto warning = collection_warning(model::RadioRequirement::Monitor);
    if (!warning.empty()) { csa_message_ = warning; publish_wifi_scan(); return; }
    const auto pinned = pcap_pinned_frequency();
    if (pinned && std::any_of(csa_plan_.targets.begin(), csa_plan_.targets.end(),
                              [&](const auto& target) { return target.frequency_mhz != pinned; })) {
        csa_message_ = "Stop target PCAP to change channel"; publish_wifi_scan(); return;
    }
    attack_kind_ = AttackKind::Csa;
    ++attack_session_epoch_;
    attack_state_ = AttackState::Starting;
    attack_terminal_state_ = AttackState::Stopped;
    attack_adapter_id_ = model_.selected_adapter_id();
    attack_interface_name_.clear();
    attack_monitor_identity_ = {};
    for (const auto& adapter : adapters_)
        if (adapter.stable_id == attack_adapter_id_) {
            attack_interface_name_ = adapter.interface_name;
            attack_monitor_identity_ = monitor_identity(adapter, true);
        }
    attack_monitor_app_owned_ = active_monitor_ids_.count(attack_adapter_id_) != 0;
    attack_csa_targets_ = csa_plan_.targets;
    attack_deauth_targets_.clear();
    attack_deauth_bssid_.clear();
    attack_target_index_ = 0;
    attack_accepted_ = 0;
    attack_granted_seconds_ = 300;
    attack_granted_frames_ = platform::kMaxAttackFrames;
    attack_started_tick_ = lv_tick_get();
    attack_last_burst_tick_ = attack_started_tick_;
    attack_detail_.clear();
    csa_message_ = attack_progress();
    launch_attack_start(0);
    publish_wifi_scan();
}

const char* BaseViewModel::attack_state_label() const {
    if (attack_kind_ == AttackKind::Handshake && handshake_switch_pending_ &&
        attack_state_ == AttackState::Running) return "SWITCHING";
    switch (attack_state_) {
        case AttackState::Starting: return "STARTING";
        case AttackState::Running: return "RUNNING";
        case AttackState::Pausing: return "CAPTURING";
        case AttackState::WaitingRearm: return "DEAUTH PAUSED";
        case AttackState::Rearming: return "RE-ARMING";
        case AttackState::Stopping: return "STOPPING";
        case AttackState::Stopped: return "STOPPED";
        case AttackState::Timeout: return "TIMEOUT";
        case AttackState::Error: return "ERROR";
    }
    return "ERROR";
}

std::string BaseViewModel::attack_progress() const {
    const auto feature = attack_kind_ == AttackKind::Csa ? "CSA" :
        attack_kind_ == AttackKind::Handshake ? "HANDSHAKE" : "DEAUTH";
    const auto elapsed = std::min<unsigned>(attack_granted_seconds_, lv_tick_elaps(attack_started_tick_) / 1000);
    const auto remaining = attack_granted_seconds_ > elapsed ? attack_granted_seconds_ - elapsed : 0;
    if (attack_kind_ == AttackKind::Handshake && attack_state_ == AttackState::WaitingRearm) {
        auto text = std::string("DEAUTH PAUSED • CAPTURING\nPress Enter to re-arm • Esc Stop\nKernel accepted total " ) +
            std::to_string(attack_accepted_) + "; arm " + std::to_string(attack_arm_accepted_) +
            "/" + std::to_string(attack_granted_frames_) + " frames";
        if (!attack_detail_.empty()) text += "\n" + attack_detail_;
        return text;
    }
    auto text = std::string(feature) + " " + attack_state_label() + " • " + std::to_string(elapsed) +
        "s elapsed • " + std::to_string(remaining) + "s remaining in arm\nKernel accepted total " +
        std::to_string(attack_accepted_) + "; arm " + std::to_string(attack_arm_accepted_) +
        "/" + std::to_string(attack_granted_frames_) + " frames; over-air delivery unverified";
    if (!attack_detail_.empty()) text += "\n" + attack_detail_;
    return text;
}

bool BaseViewModel::attack_reply_poisoned(const std::string& reply) const {
    return reply == "Transmit helper timeout" || reply == "Monitor helper disconnected" ||
           reply == "Monitor helper protocol error" || reply == "Monitor session unavailable";
}

void BaseViewModel::launch_attack_start(unsigned frequency_mhz) {
    if (attack_job_.valid() || attack_kind_ == AttackKind::None) return;
    auto* session = &monitor_session_for(attack_adapter_id_);
    const auto kind = attack_kind_;
    const auto reserve_mib = model_.reserve_mib();
    const auto capture_bssid = handshake_ap_bssid_;
    const auto capture_station = handshake_station_;
    const auto capture_frequency = handshake_frequency_mhz_;
    const auto session_epoch = attack_session_epoch_;
    try {
        attack_job_ = std::async(std::launch::async, [this, session, kind, frequency_mhz,
            reserve_mib, capture_bssid, capture_station, capture_frequency, session_epoch] {
            AttackTaskResult result;
            result.task = AttackTask::Start;
            result.session_epoch = session_epoch;
            if (kind == AttackKind::Deauth || kind == AttackKind::Handshake) {
                result.reply = session->tune(frequency_mhz);
                if (result.reply != "OK") {
                    result.cleanup_reply = session->end_attack();
                    return result;
                }
            }
            if (kind == AttackKind::Handshake) {
                const int capture = session->capture_socket();
                if (capture < 0) {
                    result.reply = "Handshake capture unavailable";
                    result.cleanup_reply = session->end_attack();
                    return result;
                }
                const auto error = pcap_capture_.start(capture, reserve_mib,
                    {platform::pcap::Scope::Handshake, capture_bssid,
                     capture_frequency, capture_station});
                if (!error.empty()) {
                    result.reply = "Handshake capture failed: " + error;
                    result.cleanup_reply = session->end_attack();
                    return result;
                }
            }
            result.reply = kind == AttackKind::Handshake ? session->begin_handshake() :
                session->begin_attack(300, platform::kMaxAttackFrames);
            unsigned granted_seconds{}, granted_frames{};
            const bool parsed_grant = platform::parse_attack_grant(result.reply, granted_seconds, granted_frames);
            const bool exact_handshake_grant = kind != AttackKind::Handshake ||
                (granted_seconds == 120 && granted_frames == platform::kHandshakeAttackFrames);
            if (!parsed_grant || !exact_handshake_grant) {
                if (parsed_grant && !exact_handshake_grant) result.reply = "Invalid handshake attack grant";
                if (kind == AttackKind::Handshake) {
                    result.has_capture_result = true;
                    result.capture_result = pcap_capture_.finalize();
                }
                result.cleanup_reply = kind == AttackKind::Handshake ?
                    session->finish_handshake() : session->end_attack();
            }
            return result;
        });
    } catch (const std::system_error&) {
        handshake_switch_pending_ = false;
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Error;
        attack_detail_ = "Attack worker unavailable; retrying cleanup";
        publish_wifi_scan();
    }
}

void BaseViewModel::launch_handshake_rearm() {
    if (attack_job_.valid() || attack_kind_ != AttackKind::Handshake ||
        attack_state_ != AttackState::WaitingRearm) return;
    auto* session = &monitor_session_for(attack_adapter_id_);
    const auto session_epoch = attack_session_epoch_;
    attack_state_ = AttackState::Rearming;
    attack_detail_ = "Requesting fresh bounded deauth grant";
    handshake_message_ = attack_progress();
    try {
        attack_job_ = std::async(std::launch::async, [this, session, session_epoch] {
            AttackTaskResult result;
            result.task = AttackTask::Rearm;
            result.session_epoch = session_epoch;
            result.reply = session->renew_handshake();
            unsigned seconds{}, frames{};
            const bool parsed = platform::parse_attack_grant(result.reply, seconds, frames);
            if (!parsed || seconds != 120 || frames != platform::kHandshakeAttackFrames) {
                if (parsed) result.reply = "Invalid handshake attack grant";
                result.cleanup_reply = session->finish_handshake();
                result.has_capture_result = true;
                result.capture_result = pcap_capture_.finalize();
            }
            return result;
        });
    } catch (const std::system_error&) {
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Error;
        attack_detail_ = "Re-arm worker unavailable";
    }
    publish_wifi_scan();
}

void BaseViewModel::launch_attack_burst() {
    if (attack_job_.valid() || attack_state_ != AttackState::Running ||
        lv_tick_elaps(attack_last_burst_tick_) < 500) return;
    if (attack_kind_ == AttackKind::Handshake &&
        (pcap_capture_.failed() || pcap_capture_.handshake_complete())) return;
    if (attack_kind_ == AttackKind::Handshake &&
        (platform::pcap::handshake_arm_decision(false, false, attack_arm_accepted_,
            attack_granted_frames_, lv_tick_elaps(attack_started_tick_) / 1000u,
            attack_granted_seconds_) == platform::pcap::HandshakeArmDecision::Pause ||
         !platform::pcap::handshake_arm_deadline_safe(lv_tick_elaps(attack_started_tick_),
            attack_granted_seconds_, platform::kHandshakeArmDeadlineMarginMs))) {
        request_handshake_pause(attack_arm_accepted_ >= attack_granted_frames_ ?
            "Per-arm frame budget exhausted" : "Per-arm time budget exhausted");
        return;
    }
    auto* session = &monitor_session_for(attack_adapter_id_);
    const auto session_epoch = attack_session_epoch_;
    attack_last_burst_tick_ = lv_tick_get();
    try {
        if (attack_kind_ == AttackKind::Deauth || attack_kind_ == AttackKind::Handshake) {
            if (attack_deauth_targets_.empty()) { request_attack_stop("Target list unavailable"); return; }
            const auto bssid = attack_deauth_bssid_;
            const auto target = attack_deauth_targets_[attack_target_index_];
            const bool handshake = attack_kind_ == AttackKind::Handshake;
            attack_target_index_ = (attack_target_index_ + 1) % attack_deauth_targets_.size();
            attack_job_ = std::async(std::launch::async, [session, bssid, target, handshake, session_epoch] {
                AttackTaskResult result;
                result.task = AttackTask::Burst;
                result.session_epoch = session_epoch;
                result.expected = target == "ff:ff:ff:ff:ff:ff" ? 3u : 6u;
                result.reply = handshake ? session->handshake_deauthenticate(bssid, target, 3) :
                                           session->deauthenticate(bssid, target, 3);
                return result;
            });
        } else {
            if (attack_csa_targets_.empty()) { request_attack_stop("Target list unavailable"); return; }
            const auto target = attack_csa_targets_[attack_target_index_];
            attack_target_index_ = (attack_target_index_ + 1) % attack_csa_targets_.size();
            attack_job_ = std::async(std::launch::async, [session, target, session_epoch] {
                AttackTaskResult result;
                result.task = AttackTask::Burst;
                result.session_epoch = session_epoch;
                result.expected = 6;
                result.reply = session->tune(target.frequency_mhz);
                if (result.reply == "OK")
                    result.reply = session->channel_switch(target.bssid, target.ssid,
                        target.frequency_mhz, target.target_frequency_mhz, target.beacon_interval,
                        target.capability, 3);
                return result;
            });
        }
    } catch (const std::system_error&) {
        handshake_switch_pending_ = false;
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Error;
        attack_detail_ = "Attack worker unavailable";
    }
}

void BaseViewModel::launch_handshake_pause_end() {
    if (attack_job_.valid() || attack_kind_ != AttackKind::Handshake ||
        attack_state_ != AttackState::Pausing) return;
    auto* session = &monitor_session_for(attack_adapter_id_);
    const auto session_epoch = attack_session_epoch_;
    try {
        attack_job_ = std::async(std::launch::async, [session, session_epoch] {
            AttackTaskResult result;
            result.task = AttackTask::PauseEnd;
            result.session_epoch = session_epoch;
            result.reply = session->end_attack();
            return result;
        });
    } catch (const std::system_error&) {
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Error;
        attack_detail_ = "Could not end bounded deauth arm";
    }
}

void BaseViewModel::launch_attack_end() {
    if (attack_job_.valid() || attack_kind_ == AttackKind::None) return;
    auto* session = &monitor_session_for(attack_adapter_id_);
    const auto kind = attack_kind_;
    const auto session_epoch = attack_session_epoch_;
    try {
        attack_job_ = std::async(std::launch::async, [this, session, kind, session_epoch] {
            AttackTaskResult result;
            result.task = AttackTask::End;
            result.session_epoch = session_epoch;
            result.reply = kind == AttackKind::Handshake ?
                session->finish_handshake() : session->end_attack();
            if (kind == AttackKind::Handshake) {
                result.has_capture_result = true;
                result.capture_result = pcap_capture_.finalize();
            }
            return result;
        });
    } catch (const std::system_error&) {
        handshake_switch_pending_ = false;
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Error;
        attack_detail_ = "Could not start cleanup worker; retrying";
        publish_wifi_scan();
    }
}

void BaseViewModel::launch_attack_recovery(const std::string& failure) {
    if (attack_job_.valid() || attack_kind_ == AttackKind::None) return;
    handshake_switch_pending_ = false;
    attack_state_ = AttackState::Stopping;
    attack_terminal_state_ = AttackState::Error;
    attack_detail_ = failure + "\nRecovering monitor helper";
    auto* session = &monitor_session_for(attack_adapter_id_);
    const auto restart = attack_monitor_app_owned_;
    const auto interface_name = attack_interface_name_;
    const auto kind = attack_kind_;
    const auto session_epoch = attack_session_epoch_;
    const auto identity = attack_monitor_identity_;
    try {
        attack_job_ = std::async(std::launch::async,
            [this, session, restart, interface_name, identity, kind, session_epoch] {
            AttackTaskResult result;
            result.task = AttackTask::Recover;
            result.session_epoch = session_epoch;
            if (kind == AttackKind::Handshake) (void)session->finish_handshake();
            else (void)session->end_attack();
            if (kind == AttackKind::Handshake) {
                result.has_capture_result = true;
                result.capture_result = pcap_capture_.finalize();
            }
            const auto stopped = session->stop();
            if (!restart) { result.reply = stopped; return result; }
            if (interface_name.empty()) {
                result.reply = "Recovery restart failed: adapter interface unavailable";
                return result;
            }
            const auto started = session->start(identity);
            result.monitor_restarted = started == "Monitor on";
            result.reply = result.monitor_restarted ?
                (stopped == "Monitor off" ? "Monitor helper restarted" :
                 "Monitor helper restarted; reap warning: " + stopped) :
                "Recovery restart failed: " + started + "; reap: " + stopped;
            return result;
        });
    } catch (const std::system_error&) {
        handshake_switch_pending_ = false;
        attack_state_ = AttackState::Stopping;
        attack_terminal_state_ = AttackState::Error;
        attack_detail_ = failure + "\nRecovery worker unavailable; retrying cleanup";
        publish_wifi_scan();
    }
}

void BaseViewModel::request_attack_stop(const std::string& reason) {
    if (attack_kind_ == AttackKind::None || attack_state_ == AttackState::Stopping) return;
    handshake_switch_pending_ = false;
    attack_state_ = AttackState::Stopping;
    attack_terminal_state_ = AttackState::Stopped;
    attack_detail_ = reason;
    if (!attack_job_.valid()) launch_attack_end();
    if (attack_kind_ == AttackKind::Deauth) deauth_message_ = attack_progress();
    else if (attack_kind_ == AttackKind::Handshake) handshake_message_ = attack_progress();
    else csa_message_ = attack_progress();
    publish_wifi_scan();
}

void BaseViewModel::request_handshake_pause(const std::string& reason) {
    if (attack_kind_ != AttackKind::Handshake || attack_state_ != AttackState::Running) return;
    attack_state_ = AttackState::Pausing;
    attack_detail_ = reason;
    if (!attack_job_.valid()) launch_handshake_pause_end();
    handshake_message_ = attack_progress();
    publish_wifi_scan();
}

void BaseViewModel::finish_attack_session(AttackState state, const std::string& detail) {
    if (attack_kind_ == AttackKind::None) return;
    handshake_switch_pending_ = false;
    handshake_grant_active_ = false;
    attack_state_ = state;
    attack_detail_ = detail;
    const auto kind = attack_kind_;
    const auto final = attack_progress();
    if (kind == AttackKind::Deauth) { deauth_sent_ = true; deauth_message_ = final; }
    else if (kind == AttackKind::Handshake) { handshake_finished_ = true; handshake_message_ = final; }
    else { csa_sent_ = true; csa_message_ = final; }
    attack_kind_ = AttackKind::None;
    attack_adapter_id_.clear();
    attack_interface_name_.clear();
    attack_monitor_identity_ = {};
    attack_deauth_targets_.clear();
    attack_csa_targets_.clear();
    publish_wifi_scan();
    if (quit_after_attack_) {
        quit_after_attack_ = false;
        quit_requested_subject_.set(true);
    }
}

void BaseViewModel::update_attack_session() {
    if (attack_kind_ == AttackKind::None) return;
    const auto expected_view = attack_kind_ == AttackKind::Deauth ? 18 :
                               attack_kind_ == AttackKind::Handshake ? 25 : 20;
    if (attack_state_ != AttackState::Stopping &&
        (model_.current_page() != model::AppPage::WifiScan || wifi_view_ != expected_view ||
         model_.selected_adapter_id() != attack_adapter_id_))
        request_attack_stop("Session context changed");
    if (attack_kind_ != AttackKind::Handshake &&
        (attack_state_ == AttackState::Starting || attack_state_ == AttackState::Running) &&
        lv_tick_elaps(attack_started_tick_) >= attack_granted_seconds_ * 1000u) {
        request_attack_stop("Maximum runtime reached");
        attack_terminal_state_ = AttackState::Timeout;
    }
    if (attack_job_.valid() && attack_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        AttackTaskResult result;
        try { result = attack_job_.get(); }
        catch (const std::exception&) { launch_attack_recovery("Attack task failed"); return; }
        if (result.session_epoch != attack_session_epoch_) {
            request_attack_stop("Stale attack result rejected");
            attack_terminal_state_ = AttackState::Error;
            return;
        }
        std::string capture_error;
        if (result.has_capture_result) {
            pcap_status_.set(result.capture_result.ok ? "P" : "PCAP!");
            if (result.capture_result.ok)
                pcap_message_ = "Saved " + std::to_string(result.capture_result.frames) +
                    " frames to " + result.capture_result.path;
            else {
                capture_error = result.capture_result.error.empty() ?
                    "PCAP finalization failed" : result.capture_result.error;
                pcap_message_ = capture_error;
                attack_terminal_state_ = AttackState::Error;
            }
            refresh_pcap_files();
        }
        if (result.task == AttackTask::Start || result.task == AttackTask::Rearm) {
            unsigned seconds{}, frames{};
            const bool valid = platform::parse_attack_grant(result.reply, seconds, frames);
            if (!valid) {
                const auto failure = (attack_kind_ == AttackKind::Csa ? "CSA start failed: " :
                    attack_kind_ == AttackKind::Handshake ? "Handshake start failed: " : "Deauth start failed: ") + result.reply;
                if (attack_reply_poisoned(result.reply) || attack_reply_poisoned(result.cleanup_reply))
                    launch_attack_recovery(failure);                else finish_attack_session(AttackState::Error, failure +
                    (result.cleanup_reply.empty() || result.cleanup_reply == "ATTACK ENDED" ? "" :
                     "\nCleanup failed: " + result.cleanup_reply) +
                    (capture_error.empty() ? "" : "\n" + capture_error));
                return;
            }
            attack_granted_seconds_ = seconds;
            attack_granted_frames_ = frames;
            if (attack_kind_ == AttackKind::Handshake) handshake_grant_active_ = true;
            if (attack_state_ == AttackState::Stopping) launch_attack_end();
            else {
                attack_state_ = AttackState::Running;
                if (attack_kind_ == AttackKind::Handshake) {
                    pcap_status_.set("REC HS");
                    if (result.task == AttackTask::Rearm) attack_arm_accepted_ = 0;
                }
                attack_started_tick_ = lv_tick_get();
                // Always honor a full app-side cadence interval after a new
                // grant. The helper intentionally carries its last-burst time
                // across END/BEGIN, so an immediate restart must not burst.
                attack_last_burst_tick_ = attack_started_tick_;
            }
        } else if (result.task == AttackTask::Burst) {
            unsigned accepted{};
            bool partial{};
            const bool valid = platform::parse_transmit_reply(result.reply, result.expected, accepted, partial);
            if (valid) {
                attack_accepted_ += accepted;
                if (attack_kind_ == AttackKind::Handshake) attack_arm_accepted_ += accepted;
            }
            if (!valid) {
                if (attack_kind_ == AttackKind::Handshake &&
                    (result.reply == "Transmit helper timeout" || result.reply == "Attack window expired"))
                    request_handshake_pause("Per-arm time budget exhausted");
                else if (attack_reply_poisoned(result.reply)) launch_attack_recovery(result.reply);
                else {
                    handshake_switch_pending_ = false;
                    attack_state_ = AttackState::Stopping;
                    attack_terminal_state_ = AttackState::Error;
                    attack_detail_ = result.reply;
                    launch_attack_end();
                }
                return;
            }
            if (partial) {
                handshake_switch_pending_ = false;
                attack_state_ = AttackState::Stopping;
                attack_terminal_state_ = AttackState::Error;
                attack_detail_ = "Partial kernel transmit " + std::to_string(accepted) + "/" +
                                 std::to_string(result.expected) + "; stopping";
                launch_attack_end();
                return;
            }
            if (attack_state_ == AttackState::Stopping) launch_attack_end();
            else if (attack_state_ == AttackState::Pausing) launch_handshake_pause_end();
            else if (attack_kind_ == AttackKind::Handshake && handshake_switch_pending_)
                apply_handshake_switch();
            if (attack_kind_ == AttackKind::Handshake && attack_state_ == AttackState::Running &&
                attack_arm_accepted_ >= attack_granted_frames_)
                request_handshake_pause("Per-arm frame budget exhausted");
        } else if (result.task == AttackTask::PauseEnd) {
            if (result.reply != "ATTACK ENDED") {
                if (attack_reply_poisoned(result.reply)) launch_attack_recovery("Attack pause failed: " + result.reply);
                else {
                    attack_state_ = AttackState::Stopping;
                    attack_terminal_state_ = AttackState::Error;
                    attack_detail_ += "\nPause failed: " + result.reply;
                    launch_attack_end();
                }
                return;
            }
            handshake_grant_active_ = false;
            if (attack_state_ == AttackState::Stopping) { launch_attack_end(); return; }
            attack_state_ = AttackState::WaitingRearm;
            pcap_status_.set("REC HS");
            if (handshake_switch_pending_) apply_handshake_switch();
            handshake_message_ = attack_progress();
        } else if (result.task == AttackTask::End) {
            if (result.reply != "ATTACK ENDED" && attack_reply_poisoned(result.reply)) {
                launch_attack_recovery("Attack stop failed: " + result.reply);
                return;
            }
            auto detail = result.reply == "ATTACK ENDED" ? attack_detail_ :
                attack_detail_ + (attack_detail_.empty() ? "" : "\n") + "Stop failed: " + result.reply;
            if (!capture_error.empty()) detail += (detail.empty() ? "" : "\n") + capture_error;
            finish_attack_session(result.reply == "ATTACK ENDED" && capture_error.empty() ?
                                  attack_terminal_state_ : AttackState::Error, detail);
            return;
        } else {
            if (result.monitor_restarted) {
                active_monitor_ids_.insert(attack_adapter_id_);
                if (model_.selected_adapter_id() == attack_adapter_id_) monitor_owner_ = attack_adapter_id_;
            } else if (attack_monitor_app_owned_) {
                active_monitor_ids_.erase(attack_adapter_id_);
                if (monitor_owner_ == attack_adapter_id_) monitor_owner_.clear();
            }
            finish_attack_session(AttackState::Error, attack_detail_ + "\n" + result.reply +
                                  (capture_error.empty() ? "" : "\n" + capture_error));
            return;
        }
    }
    if (attack_kind_ == AttackKind::Handshake && attack_state_ != AttackState::Stopping) {
        const auto elapsed = lv_tick_elaps(attack_started_tick_) / 1000u;
        const auto target = pcap_capture_.handshake_target_summary();
        switch (platform::pcap::handshake_decision(pcap_capture_.failed(),
                target.complete, elapsed, attack_granted_seconds_)) {
            case platform::pcap::HandshakeDecision::Error:
                request_attack_stop("PCAP capture failed"); attack_terminal_state_ = AttackState::Error; return;
            case platform::pcap::HandshakeDecision::Complete:
                handshake_completed_station_ = target.completion_station;
                request_attack_stop("Coherent M1-M4 handshake captured for " +
                                    handshake_completed_station_); return;
            case platform::pcap::HandshakeDecision::Timeout: break;
            case platform::pcap::HandshakeDecision::Continue: break;
        }
    }
    if (attack_state_ == AttackState::Stopping && !attack_job_.valid()) launch_attack_end();
    else if (attack_state_ == AttackState::Pausing && !attack_job_.valid()) launch_handshake_pause_end();
    else if (attack_state_ == AttackState::Running && !attack_job_.valid()) {
        if (attack_kind_ == AttackKind::Handshake && handshake_switch_pending_) apply_handshake_switch();
        if (attack_state_ == AttackState::Running && !attack_job_.valid()) launch_attack_burst();
    }
    if (attack_kind_ != AttackKind::None) {
        const auto status = attack_progress();
        if (attack_kind_ == AttackKind::Deauth) deauth_message_ = status;
        else if (attack_kind_ == AttackKind::Handshake) handshake_message_ = status;
        else csa_message_ = status;
        publish_wifi_scan();
    }
}

void BaseViewModel::show_raw_capture_page() {
    station_inventory_entry_ = false;
    deauth_entry_ = false;
    csa_entry_ = false;
    raw_session_ = true;
    remote_session_ = false;
    pineapple_session_ = false;
    raw_auto_hop_ = false;
    wifi_view_ = 7;
    wifi_scan_details_expanded_ = true;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    if (!wifi_scan_running_) start_wifi_scan();
}
void BaseViewModel::show_channel_page(bool summary) {
    stop_wifi_capture();
    raw_session_ = remote_session_ = pineapple_session_ = pwnagotchi_session_ = false;
    channel_session_ = true;
    channel_summary_ = summary;
    channel_row_offset_ = 0;
    channel_activity_.reset({});
    model_.set_current_page(model::AppPage::WifiChannels);
    publish_navigation();
    start_wifi_scan(false);
}
void BaseViewModel::toggle_channel_view() {
    channel_summary_ = !channel_summary_;
    publish_wifi_scan();
}
void BaseViewModel::scroll_channel_rows(int direction) {
    const auto count = channel_activity_.snapshot(lv_tick_get()).size();
    if (direction > 0 && channel_row_offset_ + 4 < count) ++channel_row_offset_;
    else if (direction < 0 && channel_row_offset_) --channel_row_offset_;
    publish_wifi_scan();
}
void BaseViewModel::restart_channel_scan() {
    channel_activity_.reset({});
    start_wifi_scan(false);
}
void BaseViewModel::toggle_channel_scan() {
    if (wifi_scan_running_) stop_wifi_capture();
    else start_wifi_scan(false);
    publish_wifi_scan();
}
void BaseViewModel::show_pwnagotchi_page() {
    stop_wifi_capture();
    raw_session_ = remote_session_ = pineapple_session_ = channel_session_ = false;
    pwnagotchi_session_ = true;
    pwnagotchi_view_ = 0;
    pwnagotchi_action_cursor_ = 0;
    pwnagotchi_fox_.reset();
    pwnagotchi_cursor_ = 0;
    model_.set_current_page(model::AppPage::Pwnagotchi);
    publish_navigation();
    if (pwnagotchi_items_.empty()) start_wifi_scan(false);
    else { wifi_scan_error_ = "Paused; press D for a new scan"; publish_wifi_scan(); }
}
void BaseViewModel::move_pwnagotchi(int direction) {
    if (pwnagotchi_items_.empty()) return;
    if (pwnagotchi_view_ == 1)
        pwnagotchi_action_cursor_ = (pwnagotchi_action_cursor_ + (direction < 0 ? 1 : 1)) % 2;
    else if (pwnagotchi_view_ == 0) {
        const auto count = pwnagotchi_items_.size();
        pwnagotchi_cursor_ = (pwnagotchi_cursor_ + count + (direction < 0 ? count - 1 : 1)) % count;
    }
    publish_wifi_scan();
}
void BaseViewModel::pwnagotchi_select() {
    if (pwnagotchi_items_.empty()) return;
    if (pwnagotchi_view_ == 0) pwnagotchi_view_ = 1;
    else if (pwnagotchi_view_ == 1) {
        if (pwnagotchi_action_cursor_ == 0) pwnagotchi_view_ = 2;
        else {
            const auto item = pwnagotchi_items_[pwnagotchi_cursor_];
            if (!wifi_scan_running_) start_wifi_scan(false);
            if (!wifi_scan_running_) { publish_wifi_scan(); return; }
            if (!item.frequency_mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(),
                   static_cast<unsigned>(item.frequency_mhz)) == wifi_frequencies_.end()) {
                wifi_scan_error_ = "Device channel unavailable";
                publish_wifi_scan();
                return;
            }
            pwnagotchi_fox_.begin(item.mac, static_cast<unsigned>(item.frequency_mhz));
            pwnagotchi_view_ = 3;
            wifi_hop_tick_ = 0;
        }
    }
    publish_wifi_scan();
}
void BaseViewModel::pwnagotchi_back() {
    if (pwnagotchi_view_ >= 2) { pwnagotchi_view_ = 1; pwnagotchi_fox_.reset(); }
    else if (pwnagotchi_view_ == 1) pwnagotchi_view_ = 0;
    else { show_dashboard_page(); return; }
    wifi_hop_tick_ = 0;
    publish_wifi_scan();
}
void BaseViewModel::restart_pwnagotchi_scan() {
    pwnagotchi_items_.clear();
    pwnagotchi_cursor_ = 0;
    pwnagotchi_view_ = 0;
    pwnagotchi_fox_.reset();
    start_wifi_scan(false);
}
void BaseViewModel::toggle_pwnagotchi_scan() {
    if (wifi_scan_running_) stop_wifi_capture();
    else start_wifi_scan(false);
    publish_wifi_scan();
}
void BaseViewModel::show_bluetooth_activity_page() {
    show_bluetooth_page(0);
    bluetooth_total_ = 0;
    bluetooth_builder_ = true;
    model_.set_current_page(model::AppPage::BluetoothActivity);
    publish_navigation();
}

void BaseViewModel::show_bluetooth_swift_pair_page() {
    bluetooth_raw_hci_session_.stop();
    bluetooth_advertise_session_.stop();
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    const auto* radio = collection_bluetooth_radio();
    bluetooth_attack_profile_ = BluetoothAttackProfile::SwiftPair;
    bluetooth_attack_profile_text_ = "Swift Pair advertisement";
    bluetooth_attack_limits_ = "Broadcast only | one instance | explicit stop";
    bluetooth_attack_state_ = BluetoothAttackState::Review;
    bluetooth_attack_name_.clear();
    bluetooth_attack_adapter_ = radio ? radio->product + " (" + radio->name + ")" :
                                        "Selected adapter unavailable";
    bluetooth_attack_status_ = radio ? "Review required" : "Selected Bluetooth adapter unavailable";
    model_.set_current_page(model::AppPage::BluetoothAttack);
    publish_navigation();
}

void BaseViewModel::show_bluetooth_apple_juice_page() {
    // Page entry is deliberately inert. It may stop prior Bluetooth work, but
    // raw HCI cannot begin until two separate literal Enter presses below.
    bluetooth_advertise_session_.stop();
    if (bluetooth_sound_session_.active() || bluetooth_sound_target_stale_) {
        (void)stop_bluetooth_sound();
        invalidate_bluetooth_sound_target();
    }
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    bluetooth_raw_hci_session_.stop();
    const auto* radio = raw_hci_bluetooth_radio();
    bluetooth_attack_profile_ = BluetoothAttackProfile::AppleJuice;
    bluetooth_attack_profile_text_ = "Apple Juice raw-HCI rotation";
    bluetooth_attack_limits_ = "30 x 1 s dwell | 60 s safety cap | cleanup follows";
    bluetooth_attack_state_ = BluetoothAttackState::Review;
    bluetooth_attack_failed_ = false;
    bluetooth_attack_name_ = "No packets transmitted";
    bluetooth_attack_rotation_ = 0;
    bluetooth_attack_rotation_total_ = 30;
    bluetooth_attack_address_.clear();
    bluetooth_attack_payload_type_.clear();
    bluetooth_attack_adapter_ = radio ? radio->product + " (" + radio->name + ")" :
                                        "Selected adapter unavailable";
    const auto warning = raw_hci_bluetooth_warning();
    bluetooth_attack_status_ = warning.empty() ? "Review required; controller is powered off" : warning;
    model_.set_current_page(model::AppPage::BluetoothAttack);
    publish_navigation();
}

void BaseViewModel::bluetooth_attack_enter() {
    if (bluetooth_attack_state_ == BluetoothAttackState::Starting ||
        bluetooth_attack_state_ == BluetoothAttackState::Running) {
        if (bluetooth_attack_raw_hci()) bluetooth_raw_hci_session_.stop();
        else bluetooth_advertise_session_.stop();
        bluetooth_attack_started_ = std::chrono::steady_clock::now();
        bluetooth_attack_state_ = BluetoothAttackState::Stopping;
        bluetooth_attack_status_ = bluetooth_attack_raw_hci() ?
            "Stopping; restoring Bluetooth controller" : "Stopping and unregistering";
        return;
    }
    if (bluetooth_attack_state_ == BluetoothAttackState::Stopping) return;
    if (bluetooth_attack_state_ == BluetoothAttackState::Finished ||
        bluetooth_attack_state_ == BluetoothAttackState::Error) {
        bluetooth_attack_state_ = BluetoothAttackState::Review;
        bluetooth_attack_status_ = bluetooth_attack_raw_hci() ?
            "Review required; controller must remain powered off" : "Review required";
        bluetooth_attack_name_ = bluetooth_attack_raw_hci() ? "No packets transmitted" : "";
        bluetooth_attack_rotation_ = 0;
        bluetooth_attack_address_.clear();
        bluetooth_attack_payload_type_.clear();
        return;
    }
    const auto warning = bluetooth_attack_raw_hci() ? raw_hci_bluetooth_warning() :
                                                      bluetooth_collection_warning();
    const auto* radio = bluetooth_attack_raw_hci() ? raw_hci_bluetooth_radio() :
                                                     collection_bluetooth_radio();
    if (!warning.empty() || !radio || radio->id != model_.selected_bluetooth_id()) {
        bluetooth_attack_state_ = BluetoothAttackState::Error;
        bluetooth_attack_status_ = warning.empty() ? "Selected Bluetooth adapter unavailable" : warning;
        return;
    }
    if (bluetooth_attack_state_ == BluetoothAttackState::Review) {
        bluetooth_attack_state_ = BluetoothAttackState::Armed;
        bluetooth_attack_status_ = "Press Enter again to transmit until stopped";
        return;
    }
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    const auto seed = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    if (bluetooth_attack_raw_hci()) {
        // Propagate the exact interface and stable identity from the explicitly
        // selected inventory record. Neither layer discovers or substitutes one.
        if (!bluetooth_raw_hci_session_.start_apple_juice(
                radio->name, radio->id, seed, 60, 30, 1000)) {
            bluetooth_attack_state_ = BluetoothAttackState::Error;
            bluetooth_attack_status_ = "Raw HCI helper unavailable or selected controller busy";
            return;
        }
        bluetooth_attack_started_ = std::chrono::steady_clock::now();
        bluetooth_attack_state_ = BluetoothAttackState::Starting;
        bluetooth_attack_failed_ = false;
        bluetooth_attack_status_ = "Acquiring selected Bluetooth controller";
        bluetooth_attack_name_ = "Waiting for helper readiness; nothing transmitted yet";
        return;
    }
    platform::ble_attack::Generator generator(seed);
    const auto payload = generator.next(platform::ble_attack::Kind::SwiftPair);
    bluetooth_attack_name_.assign(payload.data.begin() + 7, payload.data.end());
    if (!bluetooth_advertise_session_.start(radio->name, radio->id, bluetooth_attack_name_)) {
        bluetooth_attack_state_ = BluetoothAttackState::Error;
        bluetooth_attack_status_ = "Bluetooth advertiser unavailable";
        bluetooth_attack_name_.clear();
        return;
    }
    bluetooth_attack_started_ = std::chrono::steady_clock::now();
    bluetooth_attack_state_ = BluetoothAttackState::Starting;
    bluetooth_attack_status_ = "Registering advertisement";
}

void BaseViewModel::bluetooth_attack_back() {
    if (bluetooth_raw_hci_session_.active()) {
        bluetooth_raw_hci_session_.stop();
        bluetooth_attack_state_ = BluetoothAttackState::Stopping;
        bluetooth_attack_status_ = "Stopping; restoring Bluetooth controller";
        return;
    }
    bluetooth_advertise_session_.stop();
    show_dashboard_page();
}

void BaseViewModel::update_bluetooth_attack() {
    if (bluetooth_attack_raw_hci()) {
        if (!bluetooth_raw_hci_session_.active()) return;
        const auto update = bluetooth_raw_hci_session_.poll();
        if (!update.empty()) {
            const bool stop_latched = bluetooth_attack_state_ == BluetoothAttackState::Stopping;
            const bool buffered_activity = update.kind == platform::RawHciPollKind::Acquiring ||
                update.kind == platform::RawHciPollKind::Ready ||
                update.kind == platform::RawHciPollKind::Progress;
            if (!(stop_latched && buffered_activity)) bluetooth_attack_status_ = update.message;
            bluetooth_attack_state_ = raw_hci_event_state(bluetooth_attack_state_, update.kind);
            if (update.kind == platform::RawHciPollKind::Ready ||
                update.kind == platform::RawHciPollKind::Progress) {
                if (update.kind == platform::RawHciPollKind::Progress && !stop_latched) {
                    bluetooth_attack_rotation_ = update.current;
                    bluetooth_attack_rotation_total_ = update.total;
                    bluetooth_attack_address_ = update.address;
                    bluetooth_attack_payload_type_ =
                        update.payload.rfind("0AFF4C000F", 0) == 0 ? "Action prompt" :
                        update.payload.rfind("14FF4C0007", 0) == 0 ? "Device prompt" : "Apple payload";
                }
                if (!stop_latched) bluetooth_attack_name_ =
                    update.kind == platform::RawHciPollKind::Ready ?
                        "Controller ready; beginning bounded rotation" : update.message;
            } else if (update.kind == platform::RawHciPollKind::Restoring ||
                       update.kind == platform::RawHciPollKind::ExpectedStop) {
                bluetooth_attack_name_ = "Transmission stopped; restoration in progress";
            } else if (update.kind == platform::RawHciPollKind::Failure) {
                bluetooth_attack_failed_ = true;
            }
        }
        if (!bluetooth_raw_hci_session_.active()) {
            const bool restored = bluetooth_raw_hci_session_.restored();
            bluetooth_attack_state_ = raw_hci_finished_state(restored, bluetooth_attack_failed_);
            if (restored) {
                if (!bluetooth_attack_failed_ && bluetooth_attack_status_.find("restored") == std::string::npos)
                    bluetooth_attack_status_ = "Finished; Bluetooth controller restored";
                bluetooth_attack_name_ = bluetooth_attack_failed_ ?
                    "Helper failed; Bluetooth controller restoration verified" :
                    "No active advertisement; restoration verified";
            } else {
                bluetooth_attack_state_ = BluetoothAttackState::Error;
                if (bluetooth_attack_status_.empty())
                    bluetooth_attack_status_ = "Raw HCI helper ended; restoration not verified";
                bluetooth_attack_name_ = "No active helper; inspect controller before reuse";
            }
            if (quit_after_bluetooth_attack_) quit_requested_subject_.set(true);
            quit_after_bluetooth_attack_ = false;
        }
        return;
    }
    if (!bluetooth_advertise_session_.active()) return;
    const auto message = bluetooth_advertise_session_.poll();
    if (message == "Advertising" && bluetooth_attack_state_ == BluetoothAttackState::Starting) {
        bluetooth_attack_state_ = BluetoothAttackState::Running;
        bluetooth_attack_status_ = "Transmitting; Enter or Esc stops";
    } else if (message == "Finished") {
        bluetooth_attack_state_ = BluetoothAttackState::Finished;
        bluetooth_attack_status_ = "Finished and unregistered";
    } else if (!message.empty()) {
        bluetooth_attack_state_ = BluetoothAttackState::Error;
        bluetooth_attack_status_ = message;
    }
    if (!bluetooth_advertise_session_.active()) return;
    const auto elapsed = std::chrono::steady_clock::now() - bluetooth_attack_started_;
    const bool starting = bluetooth_attack_state_ == BluetoothAttackState::Starting;
    const bool stopping = bluetooth_attack_state_ == BluetoothAttackState::Stopping;
    const auto deadline = starting ? std::chrono::seconds(5) : std::chrono::seconds(3);
    if ((starting || stopping) && elapsed > deadline) {
        bluetooth_advertise_session_.stop();
        bluetooth_attack_state_ = BluetoothAttackState::Error;
        bluetooth_attack_status_ = starting ? "Bluetooth advertiser startup timeout" :
                                              "Bluetooth advertiser cleanup timeout";
    }
}
std::vector<std::size_t> BaseViewModel::wifi_visible_indices() const {
    std::vector<model::ReconListEntry> entries;
    entries.reserve(wifi_networks_.size());
    for (const auto& ap : wifi_networks_)
        entries.push_back({ap.ssid, ap.bssid, ap.vendor, ap.channel, ap.rssi,
                           ap.has_rssi, ap.last_seen});
    return model::recon_order(entries, wifi_search_, wifi_sort_, lv_tick_get());
}
std::size_t BaseViewModel::wifi_visible_cursor(const std::vector<std::size_t>& order) const {
    const auto it = std::find(order.begin(), order.end(), wifi_scan_detail_index_);
    return it == order.end() ? 0 : static_cast<std::size_t>(it - order.begin());
}
void BaseViewModel::wifi_begin_search() {
    if (wifi_view_ != 0) return;
    wifi_search_backup_ = wifi_search_;
    wifi_search_.clear();
    wifi_search_editing_ = true;
    publish_wifi_scan();
}
void BaseViewModel::wifi_search_key(uint32_t key) {
    if (!wifi_search_editing_) return;
    if (key == LV_KEY_ESC) wifi_search_ = wifi_search_backup_;
    else if (key != LV_KEY_ENTER) edit_recon_query(wifi_search_, key);
    if (key == LV_KEY_ESC || key == LV_KEY_ENTER) wifi_search_editing_ = false;
    const auto visible = wifi_visible_indices();
    if (!visible.empty() && std::find(visible.begin(), visible.end(), wifi_scan_detail_index_) == visible.end())
        wifi_scan_detail_index_ = visible.front();
    publish_wifi_scan();
}
void BaseViewModel::wifi_cycle_sort() {
    if (wifi_view_ != 0) return;
    wifi_sort_ = static_cast<model::ReconSort>((static_cast<int>(wifi_sort_) + 1) % 5);
    publish_wifi_scan();
}
void BaseViewModel::show_bluetooth_page(uint32_t filter, bool device_list) {
    bluetooth_evidence_.stop();
    stop_wifi_capture();
    gps_log_.stop();
    wardrive_session_ = false;
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    if (bluetooth_sound_session_.active() || bluetooth_sound_target_stale_) {
        (void)stop_bluetooth_sound();
        invalidate_bluetooth_sound_target();
    }
    bluetooth_feed_.clear();
    bluetooth_search_.clear();
    bluetooth_search_editing_ = false;
    const auto* radio = collection_bluetooth_radio();
    const std::string adapter_id = radio ? radio->id : model_.selected_bluetooth_id();
    bluetooth_adapter_name_ = radio ? radio->name : "Selected adapter unavailable";
    if (adapter_id != bluetooth_adapter_id_) {
        bluetooth_devices_.clear();
        bluetooth_index_.clear();
        bluetooth_total_ = 0;
        bluetooth_adapter_id_ = adapter_id;
    }
    bluetooth_fox_.reset();
    bluetooth_feed_offset_ = 0;
    bluetooth_filter_ = filter;
    bluetooth_builder_ = filter != 0 || device_list;
    const bool collected = filter != 0 ?
        std::any_of(bluetooth_devices_.begin(), bluetooth_devices_.end(),
            [filter](const auto& item) { return (item.classification.matches & filter) != 0; }) :
        device_list && !bluetooth_devices_.empty();
    // Dedicated filtered scans render the live device inventory, not the raw
    // advertisement feed. New matches are therefore selectable immediately.
    bluetooth_view_ = (device_list || filter != 0) ? 2 : 0;
    bluetooth_cursor_ = bluetooth_action_cursor_ = 0;
    bluetooth_action_record_ = static_cast<std::size_t>(-1);
    bluetooth_filter_cursor_ = 0;
    bluetooth_status_ = collected ? "Paused; press D for a new scan" : "Starting";
    model_.set_current_page(model::AppPage::BluetoothCapture);
    publish_navigation();
    if (!collected) bluetooth_start_stop();
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::show_find_my_sound_page() {
    show_bluetooth_page(platform::ble::bit(platform::ble::Kind::FindMy), true);
}
std::vector<std::size_t> BaseViewModel::bluetooth_adapter_indices() const {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < radio_list_.devices.size(); ++i)
        if (radio_list_.devices[i].kind == "Bluetooth") indices.push_back(i);
    return indices;
}
const platform::RadioDevice* BaseViewModel::collection_bluetooth_radio() const {
    const auto& saved = model_.selected_bluetooth_id();
    if (saved.empty() || radio_busy()) return nullptr;
    const auto it = std::find_if(radio_list_.devices.begin(), radio_list_.devices.end(), [&](const auto& item) {
        return item.kind == "Bluetooth" && item.state == "On" && item.id == saved;
    });
#if defined(__linux__) && !USE_DESKTOP
    if (it != radio_list_.devices.end() &&
        !std::ifstream("/sys/class/bluetooth/" + it->name + "/uevent")) return nullptr;
#endif
    return it == radio_list_.devices.end() ? nullptr : &*it;
}

const platform::RadioDevice* BaseViewModel::raw_hci_bluetooth_radio() const {
    const auto& saved = model_.selected_bluetooth_id();
    if (saved.empty() || radio_busy()) return nullptr;
    const auto it = std::find_if(radio_list_.devices.begin(), radio_list_.devices.end(), [&](const auto& item) {
        return item.kind == "Bluetooth" && item.id == saved;
    });
#if defined(__linux__) && !USE_DESKTOP
    if (it != radio_list_.devices.end() &&
        !std::ifstream("/sys/class/bluetooth/" + it->name + "/uevent")) return nullptr;
#endif
    return it == radio_list_.devices.end() ? nullptr : &*it;
}

std::string BaseViewModel::raw_hci_bluetooth_warning() const {
    if (radio_busy()) return "Bluetooth adapters are updating";
    if (model_.selected_bluetooth_id().empty()) return "Select a dedicated Bluetooth adapter first";
    const auto* radio = raw_hci_bluetooth_radio();
    if (!radio || radio->id != model_.selected_bluetooth_id())
        return "Selected Bluetooth adapter unavailable";
    if (radio->state != "Off")
        return "Power off the selected dedicated Bluetooth adapter first";
    return {};
}
void BaseViewModel::show_bluetooth_adapters_page() {
    const auto indices = bluetooth_adapter_indices();
    bluetooth_radio_cursor_ = 0;
    for (std::size_t i = 0; i < indices.size(); ++i)
        if (radios()[indices[i]].id == model_.selected_bluetooth_id()) bluetooth_radio_cursor_ = i;
    bluetooth_adapter_details_expanded_ = false;
    model_.set_current_page(model::AppPage::BluetoothAdapters);
    publish_navigation();
    refresh_radios();
}
void BaseViewModel::show_radio_setup_page(bool focus_bluetooth) {
    if (focus_bluetooth) {
        for (std::size_t i = 0; i < radios().size(); ++i) {
            if (radios()[i].id == model_.selected_bluetooth_id()) {
                radio_cursor_ = i;
                break;
            }
        }
    }
    model_.set_current_page(model::AppPage::RadioSetup);
    radio_refresh_tick_ = lv_tick_get();
    publish_navigation();
    refresh_radios();
}
void BaseViewModel::move_bluetooth_adapter(int direction) {
    const auto count = bluetooth_adapter_indices().size();
    if (count) bluetooth_radio_cursor_ = (bluetooth_radio_cursor_ + count + (direction < 0 ? count - 1 : 1)) % count;
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}
void BaseViewModel::toggle_bluetooth_adapter_details() {
    bluetooth_adapter_details_expanded_ = !bluetooth_adapter_details_expanded_;
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}
void BaseViewModel::select_bluetooth_adapter() {
    const auto indices = bluetooth_adapter_indices();
    if (radio_busy() || bluetooth_radio_cursor_ >= indices.size()) return;
    const auto& radio = radios()[indices[bluetooth_radio_cursor_]];
    radio_list_.message = model_.set_selected_bluetooth_id(radio.id) ?
        (radio.state == "On" ? "Adapter saved" : "Adapter saved; enable for scans") :
        "Could not save adapter";
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}
void BaseViewModel::bluetooth_start_stop() {
    if (bluetooth_session_.active() || bluetooth_hci_session_.active()) {
        bluetooth_session_.stop();
        bluetooth_hci_session_.stop();
        bluetooth_status_ = "Paused";
    } else {
        bluetooth_hci_retries_ = 0;
        const auto warning = bluetooth_collection_warning();
        const auto* radio = collection_bluetooth_radio();
        if (!warning.empty()) bluetooth_status_ = warning;
        else if (!radio) bluetooth_status_ = "Selected Bluetooth adapter unavailable";
        else if (!bluetooth_hci_session_.start(radio->name))
            bluetooth_status_ = "Raw Bluetooth helper unavailable";
        else if (!bluetooth_session_.start(radio->name, true)) {
            bluetooth_hci_session_.stop();
            bluetooth_status_ = "Bluetooth discovery unavailable";
        } else bluetooth_status_ = std::string("Starting ") + radio->name;
    }
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_restart_scan() {
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    // Clear stale observations before startup so a failed restart cannot leave
    // a rotated Find My address selectable for another targeted operation.
    invalidate_bluetooth_sound_target();
    bluetooth_status_ = "Starting";
    bluetooth_start_stop();
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::invalidate_bluetooth_sound_target() {
    bluetooth_devices_.clear();
    bluetooth_index_.clear();
    bluetooth_feed_.clear();
    bluetooth_seen_.clear();
    bluetooth_total_ = 0;
    bluetooth_cursor_ = bluetooth_feed_offset_ = 0;
    bluetooth_action_record_ = static_cast<std::size_t>(-1);
    bluetooth_sound_target_stale_ = false;
    bluetooth_sound_stage_ = BluetoothSoundStage::Connect;
}
void BaseViewModel::bluetooth_toggle_builder() {
    bluetooth_builder_ = !bluetooth_builder_;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_show_filters() {
    bluetooth_view_ = bluetooth_view_ == 1 ? 0 : 1;
    bluetooth_filter_cursor_ = 0;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_show_devices() {
    bluetooth_view_ = 2;
    bluetooth_cursor_ = 0;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_begin_search() {
    if (bluetooth_view_ != 2) return;
    bluetooth_search_backup_ = bluetooth_search_;
    bluetooth_search_.clear();
    bluetooth_search_editing_ = true;
    bluetooth_cursor_ = 0;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_search_key(uint32_t key) {
    if (!bluetooth_search_editing_) return;
    if (key == LV_KEY_ESC) bluetooth_search_ = bluetooth_search_backup_;
    else if (key != LV_KEY_ENTER) edit_recon_query(bluetooth_search_, key);
    if (key == LV_KEY_ESC || key == LV_KEY_ENTER) bluetooth_search_editing_ = false;
    bluetooth_cursor_ = 0;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_cycle_sort() {
    if (bluetooth_view_ != 2) return;
    const auto selected = bluetooth_selected();
    const auto selected_key = selected ? selected->observation.address_type + ":" +
        selected->observation.address : std::string{};
    bluetooth_sort_ = static_cast<model::ReconSort>((static_cast<int>(bluetooth_sort_) + 1) % 4);
    const auto visible = bluetooth_visible_indices();
    bluetooth_cursor_ = 0;
    for (std::size_t i = 0; i < visible.size(); ++i) {
        const auto& item = bluetooth_devices_[visible[i]];
        if (item.observation.address_type + ":" + item.observation.address == selected_key) {
            bluetooth_cursor_ = i; break;
        }
    }
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
std::vector<std::size_t> BaseViewModel::bluetooth_visible_indices() const {
    std::vector<model::ReconListEntry> entries;
    entries.reserve(bluetooth_devices_.size());
    for (const auto& item : bluetooth_devices_) {
        const bool allowed = !bluetooth_filter_ || (item.classification.matches & bluetooth_filter_);
        entries.push_back({allowed ? std::string_view(item.observation.name.empty() ? item.classification.type : item.observation.name) :
                           std::string_view{}, allowed ? std::string_view(item.observation.address) : std::string_view{},
                           allowed ? std::string_view(item.classification.vendor) : std::string_view{},
                           0, item.observation.rssi, item.observation.rssi >= -127 && item.observation.rssi <= 0,
                           item.last_seen});
    }
    auto visible = model::recon_order(entries, bluetooth_search_, bluetooth_sort_, lv_tick_get());
    visible.erase(std::remove_if(visible.begin(), visible.end(), [&](std::size_t index) {
        return bluetooth_filter_ && !(bluetooth_devices_[index].classification.matches & bluetooth_filter_);
    }), visible.end());
    return visible;
}
const BaseViewModel::BluetoothRecord* BaseViewModel::bluetooth_selected() const {
    if (bluetooth_view_ >= 3 && bluetooth_action_record_ < bluetooth_devices_.size())
        return &bluetooth_devices_[bluetooth_action_record_];
    const auto visible = bluetooth_visible_indices();
    return bluetooth_cursor_ < visible.size() ? &bluetooth_devices_[visible[bluetooth_cursor_]] : nullptr;
}
std::size_t BaseViewModel::bluetooth_action_count() const {
    const auto* selected = bluetooth_selected();
    return selected && (selected->classification.matches & platform::ble::bit(platform::ble::Kind::FindMy)) ? 3u : 2u;
}
void BaseViewModel::bluetooth_move(int direction) {
    if (bluetooth_view_ >= 4) return;
    if (bluetooth_view_ == 0) {
        if (direction < 0 && bluetooth_feed_offset_ + 1 < bluetooth_feed_.size()) ++bluetooth_feed_offset_;
        if (direction > 0 && bluetooth_feed_offset_) --bluetooth_feed_offset_;
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
        return;
    }
    std::size_t* cursor = bluetooth_view_ == 1 ? &bluetooth_filter_cursor_ :
        bluetooth_view_ == 3 ? &bluetooth_action_cursor_ : &bluetooth_cursor_;
    const auto count = bluetooth_view_ == 1 ? static_cast<std::size_t>(platform::ble::Kind::Count) + 1 :
        bluetooth_view_ == 3 ? bluetooth_action_count() : bluetooth_visible_indices().size();
    if (count) *cursor = (*cursor + count + (direction < 0 ? count - 1 : 1)) % count;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_select() {
    if (bluetooth_view_ == 6) {
        if (bluetooth_sound_state_ == BluetoothSoundState::Starting) return;
        if (bluetooth_sound_state_ == BluetoothSoundState::Finished ||
            bluetooth_sound_state_ == BluetoothSoundState::Uncertain ||
            bluetooth_sound_state_ == BluetoothSoundState::Cleanup ||
            bluetooth_sound_state_ == BluetoothSoundState::Error) {
            // Find My devices can rotate addresses or temporarily stop accepting links
            // after a sound request. Never retry the stale captured record.
            bluetooth_sound_state_ = BluetoothSoundState::Review;
            bluetooth_sound_status_ = "Rescanning for a fresh Find My observation";
            bluetooth_sound_profile_.clear();
            bluetooth_sound_stage_ = BluetoothSoundStage::Connect;
            bluetooth_view_ = 2;
            bluetooth_action_record_ = static_cast<std::size_t>(-1);
            bluetooth_restart_scan();
            return;
        }
        const auto* selected = bluetooth_selected();
        const auto* radio = collection_bluetooth_radio();
        const auto warning = bluetooth_collection_warning();
        if (!selected || !(selected->classification.matches & platform::ble::bit(platform::ble::Kind::FindMy))) {
            bluetooth_sound_state_ = BluetoothSoundState::Error;
            bluetooth_sound_status_ = "Selected device is not classified as Find My";
        } else if (!warning.empty() || !radio || radio->id != model_.selected_bluetooth_id()) {
            bluetooth_sound_state_ = BluetoothSoundState::Error;
            bluetooth_sound_status_ = warning.empty() ? "Selected Bluetooth adapter unavailable" : warning;
        } else {
            // Freeze the exact target and physical adapter before stopping scan owners.
            // The device vector and live adapter inventory must not select a replacement.
            const std::string adapter_name = radio->name;
            const std::string adapter_id = radio->id;
            const std::string target_address = selected->observation.address;
            const std::string target_address_type = selected->observation.address_type;
            const bool direct_airtag = selected->direct_airtag;
            bluetooth_session_.stop();
            bluetooth_hci_session_.stop();
            if (bluetooth_sound_session_.start(adapter_name, adapter_id, target_address,
                                                target_address_type, direct_airtag)) {
                bluetooth_sound_target_stale_ = true;
                bluetooth_sound_state_ = BluetoothSoundState::Starting;
                bluetooth_sound_status_ = "Starting Find My sound request";
                bluetooth_sound_profile_.clear();
                bluetooth_sound_stage_ = BluetoothSoundStage::Connect;
                bluetooth_sound_started_ = std::chrono::steady_clock::now();
                bluetooth_status_ = "Paused for Find My sound operation";
            } else {
                bluetooth_sound_state_ = BluetoothSoundState::Error;
                bluetooth_sound_status_ = "Find My sound helper unavailable";
            }
        }
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
        return;
    }
    if (bluetooth_view_ == 0) { bluetooth_start_stop(); return; }
    if (bluetooth_view_ == 1) {
        bluetooth_filter_ = bluetooth_filter_cursor_ ?
            bluetooth_filter_ ^ platform::ble::bit(static_cast<platform::ble::Kind>(bluetooth_filter_cursor_ - 1)) : 0;
        bluetooth_feed_.clear();
        bluetooth_feed_offset_ = 0;
        bluetooth_cursor_ = 0;
    } else if (bluetooth_view_ == 2 && bluetooth_selected()) {
        bluetooth_action_record_ = bluetooth_visible_indices()[bluetooth_cursor_];
        bluetooth_action_cursor_ = 0;
        bluetooth_view_ = 3;
    } else if (bluetooth_view_ == 3 && bluetooth_selected()) {
        if (bluetooth_action_cursor_ == 1) {
            const auto warning = bluetooth_collection_warning();
            if (!warning.empty()) {
                bluetooth_status_ = warning;
                bluetooth_generation_.set(bluetooth_generation_.value() + 1);
                return;
            }
        }
        bluetooth_view_ = bluetooth_action_cursor_ == 0 ? 4 :
                          bluetooth_action_cursor_ == 1 ? 5 : 6;
        if (bluetooth_view_ == 5) {
            bluetooth_fox_.begin(bluetooth_selected()->observation.address, 0);
            if (!bluetooth_session_.active() || !bluetooth_hci_session_.active()) {
                bluetooth_session_.stop();
                bluetooth_hci_session_.stop();
                bluetooth_start_stop();
            }
        } else if (bluetooth_view_ == 6) {
            bluetooth_sound_state_ = BluetoothSoundState::Review;
            bluetooth_sound_status_ = "Press Enter to play sound on this device";
            bluetooth_sound_profile_.clear();
            bluetooth_sound_stage_ = BluetoothSoundStage::Connect;
        }
    }
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
void BaseViewModel::bluetooth_back() {
    if (bluetooth_view_ == 6) {
        const auto outcome = stop_bluetooth_sound();
        if (outcome == BluetoothSoundStopOutcome::Accepted ||
            outcome == BluetoothSoundStopOutcome::Uncertain ||
            outcome == BluetoothSoundStopOutcome::Cleanup ||
            outcome == BluetoothSoundStopOutcome::Error) {
            bluetooth_generation_.set(bluetooth_generation_.value() + 1);
            return;
        }
        if (bluetooth_sound_target_stale_) {
            bluetooth_sound_profile_.clear();
            bluetooth_view_ = 2;
            bluetooth_restart_scan();
            return;
        }
        bluetooth_sound_state_ = BluetoothSoundState::Review;
        bluetooth_sound_status_ = "Press Enter to play sound";
        bluetooth_sound_profile_.clear();
        bluetooth_sound_stage_ = BluetoothSoundStage::Connect;
        bluetooth_view_ = 3;
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
        return;
    }
    bluetooth_view_ = bluetooth_view_ >= 4 ? 3 : bluetooth_view_ == 3 ? 2 : 0;
    if (bluetooth_view_ == 2 && bluetooth_action_record_ < bluetooth_devices_.size()) {
        const auto visible = bluetooth_visible_indices();
        const auto it = std::find(visible.begin(), visible.end(), bluetooth_action_record_);
        bluetooth_cursor_ = it == visible.end() ? 0 : static_cast<std::size_t>(it - visible.begin());
        bluetooth_action_record_ = static_cast<std::size_t>(-1);
    }
    if (bluetooth_view_ != 5) bluetooth_fox_.reset();
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
bool BaseViewModel::apply_bluetooth_sound_accepted(std::string_view status) {
    if (!platform::is_findmy_accepted_status(status)) return false;
    bluetooth_sound_state_ = BluetoothSoundState::Finished;
    bluetooth_sound_stage_ = BluetoothSoundStage::Command;
    bluetooth_sound_profile_ = std::string(status.substr(9));
    bluetooth_sound_status_ = "Command accepted; playback not verified. Enter to rescan";
    return true;
}
bool BaseViewModel::apply_bluetooth_sound_uncertain(std::string_view status) {
    if (!platform::is_findmy_submission_uncertain(status)) return false;
    bluetooth_sound_state_ = BluetoothSoundState::Uncertain;
    bluetooth_sound_stage_ = BluetoothSoundStage::Command;
    bluetooth_sound_profile_.clear();
    bluetooth_sound_status_ = std::string(status) + ". Enter to rescan";
    return true;
}
bool BaseViewModel::apply_bluetooth_sound_cleanup(std::string_view status) {
    if (!platform::is_findmy_cleanup_warning(status)) return false;
    bluetooth_sound_state_ = BluetoothSoundState::Cleanup;
    bluetooth_sound_stage_ = BluetoothSoundStage::Command;
    bluetooth_sound_profile_.clear();
    bluetooth_sound_status_ = std::string(status) + ". Enter to rescan";
    return true;
}
void BaseViewModel::retain_bluetooth_sound_progress() {
    bluetooth_sound_stage_ = model::advance_find_my_sound_stage(
        bluetooth_sound_stage_, bluetooth_sound_session_.last_progress());
}
BaseViewModel::BluetoothSoundStopOutcome BaseViewModel::stop_bluetooth_sound(bool timed_out) {
    const bool was_active = bluetooth_sound_session_.active();
    const auto final = bluetooth_sound_session_.stop();
    retain_bluetooth_sound_progress();
    if (apply_bluetooth_sound_accepted(final)) return BluetoothSoundStopOutcome::Accepted;
    if (apply_bluetooth_sound_uncertain(final)) return BluetoothSoundStopOutcome::Uncertain;
    if (apply_bluetooth_sound_cleanup(final)) return BluetoothSoundStopOutcome::Cleanup;
    if (platform::preserve_findmy_stop_status(final)) {
        bluetooth_sound_state_ = BluetoothSoundState::Error;
        bluetooth_sound_status_ = final;
        return BluetoothSoundStopOutcome::Error;
    }
    if (!was_active) return BluetoothSoundStopOutcome::Inactive;
    bluetooth_sound_state_ = BluetoothSoundState::Error;
    bluetooth_sound_status_ = platform::findmy_cancel_status(final, timed_out);
    return BluetoothSoundStopOutcome::Cancelled;
}
void BaseViewModel::update_bluetooth_sound() {
    if (bluetooth_sound_session_.active() &&
        (model_.current_page() != model::AppPage::BluetoothCapture || bluetooth_view_ != 6)) {
        (void)stop_bluetooth_sound();
        invalidate_bluetooth_sound_target();
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
        return;
    }
    if (!bluetooth_sound_session_.active()) return;
    const auto message = bluetooth_sound_session_.poll();
    retain_bluetooth_sound_progress();
    if (!message.empty()) {
        if (bluetooth_sound_session_.active()) {
            bluetooth_sound_status_ = message;
        }
        else if (apply_bluetooth_sound_accepted(message)) {}
        else if (apply_bluetooth_sound_uncertain(message)) {}
        else if (apply_bluetooth_sound_cleanup(message)) {}
        else if (message.compare(0, 10, "Submitted ") == 0) {
            bluetooth_sound_state_ = BluetoothSoundState::Finished;
            bluetooth_sound_stage_ = BluetoothSoundStage::Command;
            bluetooth_sound_profile_ = message.substr(10);
            bluetooth_sound_status_ =
                "Command submitted; AirTag disconnected as expected. Playback not verified. Enter to rescan";
        } else {
            bluetooth_sound_state_ = BluetoothSoundState::Error;
            bluetooth_sound_status_ = message;
        }
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
    }
    if (bluetooth_sound_session_.active() &&
        std::chrono::steady_clock::now() - bluetooth_sound_started_ > std::chrono::seconds(55)) {
        (void)stop_bluetooth_sound(true);
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
    }
}
void BaseViewModel::update_bluetooth_capture() {
    update_bluetooth_sound();
    if ((model_.current_page() != model::AppPage::BluetoothCapture &&
         model_.current_page() != model::AppPage::BluetoothActivity) ||
        !bluetooth_hci_session_.active() || !bluetooth_session_.active()) return;
    std::string state;
    bluetooth_session_.poll(state); // BlueZ drives scanning; HCI delivers the uncoalesced reports below.
    if (!bluetooth_session_.active()) {
        bluetooth_hci_session_.stop();
        bluetooth_evidence_.stop();
        bluetooth_status_ = state.empty() ? "Bluetooth discovery ended" : state;
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
        return;
    }
    std::string raw_state;
    bool changed = false;
    bool evidence_error = false;
    const auto before = bluetooth_view_ == 2 ? bluetooth_visible_indices() : std::vector<std::size_t>{};
    const auto focus = bluetooth_cursor_ < before.size() ? before[bluetooth_cursor_] :
        static_cast<std::size_t>(-1);
    for (auto& sighting : bluetooth_hci_session_.poll(raw_state)) {
        ++bluetooth_total_;
        if (bluetooth_evidence_.active()) {
            std::string write_error;
            if (!bluetooth_evidence_.append(sighting, write_error)) {
                bluetooth_status_ = write_error;
                evidence_error = changed = true;
            }
        }
        const auto classified = platform::ble::classify(sighting);
        if (!bluetooth_filter_ || (classified.matches & bluetooth_filter_)) {
            if (bluetooth_feed_.size() == 64) bluetooth_feed_.pop_front();
            bluetooth_feed_.push_back({sighting, classified, 1, lv_tick_get()});
            changed = true;
        }
        if (bluetooth_builder_) {
            const auto key = sighting.address_type + ":" + sighting.address;
            const auto known = bluetooth_index_.find(key);
            if (known != bluetooth_index_.end()) {
                auto& record = bluetooth_devices_[known->second];
                const auto prior = record.classification;
                const auto prior_name = record.observation.name;
                record.direct_airtag = platform::accumulate_airtag_evidence(
                    record.direct_airtag, sighting.manufacturer_data);
                record.observation = sighting;
                if (record.observation.name.empty()) record.observation.name = prior_name;
                record.classification = classified;
                record.classification.matches |= prior.matches;
                if (!classified.matches && prior.matches) {
                    record.classification.type = prior.type;
                    record.classification.evidence = prior.evidence;
                    record.classification.detail = prior.detail;
                }
                if (record.classification.vendor == "Unknown") record.classification.vendor = prior.vendor;
                ++record.sightings;
                record.last_seen = lv_tick_get();
            } else if (bluetooth_devices_.size() < 512) {
                bluetooth_index_[key] = bluetooth_devices_.size();
                bluetooth_devices_.push_back({sighting, classified, 1, lv_tick_get(),
                    platform::is_airtag_advertisement(sighting.manufacturer_data)});
            } else {
                std::size_t stale = bluetooth_devices_.size();
                std::uint32_t oldest = 60000;
                for (std::size_t i = 0; i < bluetooth_devices_.size(); ++i) {
                    if (i == focus || i == bluetooth_action_record_) continue;
                    const auto age = lv_tick_elaps(bluetooth_devices_[i].last_seen);
                    if (age > oldest) { oldest = age; stale = i; }
                }
                if (stale < bluetooth_devices_.size()) {
                    const auto& old = bluetooth_devices_[stale].observation;
                    bluetooth_index_.erase(old.address_type + ":" + old.address);
                    bluetooth_devices_[stale] = {sighting, classified, 1, lv_tick_get(),
                        platform::is_airtag_advertisement(sighting.manufacturer_data)};
                    bluetooth_index_[key] = stale;
                } else bluetooth_status_ = "List full; recent devices kept";
            }
            changed = true;
        }
        if (bluetooth_view_ == 5)
            bluetooth_fox_.observe(sighting.address, 0, sighting.rssi, true, lv_tick_get());
    }
    if (bluetooth_view_ == 2 && focus < bluetooth_devices_.size()) {
        const auto visible = bluetooth_visible_indices();
        const auto it = std::find(visible.begin(), visible.end(), focus);
        bluetooth_cursor_ = it == visible.end() ? 0 : static_cast<std::size_t>(it - visible.begin());
    }
    if (raw_state == "Raw Bluetooth helper timed out" && bluetooth_hci_retries_ == 0) {
        const auto* radio = collection_bluetooth_radio();
        if (radio && bluetooth_hci_session_.start(radio->name)) {
            bluetooth_hci_retries_ = 1;
            bluetooth_status_ = "Retrying raw Bluetooth";
            bluetooth_generation_.set(bluetooth_generation_.value() + 1);
            return;
        }
    }
    if (!raw_state.empty() && raw_state != "Ready") {
        bluetooth_session_.stop();
        bluetooth_evidence_.stop();
        bluetooth_status_ = raw_state;
        changed = true;
    } else if (!evidence_error && (raw_state == "Ready" || state == "Scanning")) {
        bluetooth_status_ = "Raw HCI reports";
        changed = true;
    } else if (!evidence_error && !state.empty()) { bluetooth_status_ = state; changed = true; }
    if (changed) bluetooth_generation_.set(bluetooth_generation_.value() + 1);
}
std::string BaseViewModel::toggle_bluetooth_evidence() {
    if (bluetooth_evidence_.active()) {
        const auto name = bluetooth_evidence_.name();
        const auto count = bluetooth_evidence_.count();
        bluetooth_evidence_.stop();
        bluetooth_generation_.set(bluetooth_generation_.value() + 1);
        return "Saved " + std::to_string(count) + " reports to " + name;
    }
    if (model_.current_page() != model::AppPage::BluetoothCapture || bluetooth_view_ != 0 ||
        !bluetooth_hci_session_.active() || !bluetooth_session_.active())
        return "Start raw Bluetooth collection first";
    std::string error;
    if (!bluetooth_evidence_.start(bluetooth_adapter_name_, error)) return error;
    bluetooth_generation_.set(bluetooth_generation_.value() + 1);
    return "Recording Bluetooth advertisements";
}
void BaseViewModel::update_remote_bluetooth() {
    if (model_.current_page() != model::AppPage::RemoteId ||
        !bluetooth_hci_session_.active() || !bluetooth_session_.active()) return;
    std::string discovery_state;
    bluetooth_session_.poll(discovery_state);
    if (!bluetooth_session_.active()) {
        bluetooth_hci_session_.stop();
        remote_message_ = discovery_state.empty() ? "Bluetooth discovery ended" : discovery_state;
        publish_remote();
        return;
    }
    std::string raw_state;
    std::vector<platform::remote_id::Packet> incoming;
    for (const auto& sighting : bluetooth_hci_session_.poll(raw_state)) {
        platform::remote_id::Packet packet;
        if (platform::remote_id::decode_bluetooth_report(sighting, packet))
            incoming.push_back(std::move(packet));
    }
    if (!incoming.empty()) finish_remote_observations(incoming);
    if (raw_state == "Raw Bluetooth helper timed out" && bluetooth_hci_retries_++ == 0) {
        const auto* radio = collection_bluetooth_radio();
        if (radio && bluetooth_hci_session_.start(radio->name)) return;
    }
    if (!raw_state.empty() && raw_state != "Ready") {
        bluetooth_session_.stop();
        bluetooth_hci_session_.stop();
        remote_message_ = raw_state;
        publish_remote();
    }
}
void BaseViewModel::show_remote_id_page() {
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    bluetooth_hci_retries_ = 0;
    remote_session_ = true;
    raw_session_ = false;
    pineapple_session_ = false;
    remote_view_ = 0;
    remote_message_.clear();
    model_.set_current_page(model::AppPage::RemoteId);
    publish_navigation();
    if (remote_store_.size()) {
        stop_wifi_capture();
        remote_message_ = "Paused; press D for a new scan";
        publish_remote();
        return;
    }
    restart_remote_id_scan();
}
void BaseViewModel::restart_remote_id_scan() {
    stop_wifi_capture();
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    remote_store_.clear();
    remote_cursor_ = 0;
    remote_view_ = 0;
    remote_message_.clear();
    start_wifi_scan();
    const auto* radio = collection_bluetooth_radio();
    if (radio && bluetooth_hci_session_.start(radio->name)) {
        if (!bluetooth_session_.start(radio->name, true)) bluetooth_hci_session_.stop();
    }
    if (!wifi_scan_running_ && !remote_ble_active())
        remote_message_ = wifi_scan_error_.empty() ?
            "Enable a WiFi monitor or Bluetooth adapter" : wifi_scan_error_;
    else if (!wifi_scan_running_) remote_message_ = "WiFi off; Bluetooth only";
    else if (!remote_ble_active()) remote_message_ = "Bluetooth off; WiFi only";
    publish_remote();
}
void BaseViewModel::show_map_packs_page() {
    map_pack_cursor_ = model_.map_pack();
    map_preview_zoom_ = model_.map_zoom();
    map_message_ = model_.censor_enabled() ? "Censor On: Remote ID hides tiles" : "Choose a map pack";
    model_.set_current_page(model::AppPage::MapPacks);
    publish_navigation();
    map_generation_.set(map_generation_.value() + 1);
}
void BaseViewModel::move_map_pack(int direction) {
    if (map_job_.valid()) return;
    map_pack_cursor_ = direction < 0 ? (map_pack_cursor_ + platform::maps::pack_count() - 1) % platform::maps::pack_count() :
        (map_pack_cursor_ + 1) % platform::maps::pack_count();
    if (map_pack_cursor_ == 2 && map_preview_zoom_ < 10) map_preview_zoom_ = 14;
    if (map_pack_cursor_ < 2 && map_preview_zoom_ > 6) map_preview_zoom_ = 6;
    if (map_pack_cursor_ >= 3 && map_preview_zoom_ > 10) map_preview_zoom_ = 6;
    map_generation_.set(map_generation_.value() + 1);
}
void BaseViewModel::select_map_pack() {
    if (map_job_.valid()) return;
    map_progress_.cancel = false;
    map_progress_.done = 0;
    map_deleting_ = false;
    if (map_pack_cursor_ == 2) {
        int32_t lat{}, lon{};
        if (!remote_position(lat, lon)) map_message_ = "GPS fix required for local map";
        else {
            map_download_pack_ = 2;
            map_download_zoom_ = map_preview_zoom_;
            map_progress_.total = map_local_estimate() / platform::maps::kEstimatedTileBytes;
            map_message_ = "Downloading nearby tiles...";
            try { map_job_ = std::async(std::launch::async, platform::maps::install_local, lat, lon, map_download_zoom_, &map_progress_); }
            catch (const std::system_error&) { map_message_ = "Download worker unavailable"; }
        }
    } else if (platform::maps::installed_zoom(map_pack_cursor_) >= map_preview_zoom_) {
        map_message_ = model_.set_map_zoom(map_preview_zoom_) && model_.set_map_pack(map_pack_cursor_) ?
            (model_.censor_enabled() ? "Selected; Censor hides map tiles" : "Map selected for Remote ID") : "Could not save map";
    } else {
        map_message_ = "Downloading map tiles...";
        map_download_pack_ = map_pack_cursor_;
        map_download_zoom_ = map_preview_zoom_;
        map_progress_.total = map_download_pack_ >= 3 ? map_area_estimate() / platform::maps::kEstimatedTileBytes :
            platform::maps::pack(map_download_pack_).archive_bytes;
        try {
            if (map_pack_cursor_ >= 3) map_job_ = std::async(std::launch::async, platform::maps::install_area, map_pack_cursor_, map_download_zoom_, &map_progress_);
            else map_job_ = std::async(std::launch::async, platform::maps::install, map_pack_cursor_, &map_progress_);
        }
        catch (const std::system_error&) { map_message_ = "Download worker unavailable"; }
    }
    map_generation_.set(map_generation_.value() + 1);
}
void BaseViewModel::step_map_zoom(int direction) {
    if (map_job_.valid()) return;
    const auto zoom = static_cast<int>(map_preview_zoom_) + direction;
    const int min_zoom = map_pack_cursor_ == 2 ? 6 : 1;
    const int max_zoom = map_pack_cursor_ == 2 ? 16 : map_pack_cursor_ >= 3 ? 10 : 6;
    if (zoom < min_zoom || zoom > max_zoom) {
        map_message_ = "Zoom limit z" + std::to_string(min_zoom) + "-" + std::to_string(max_zoom);
        map_generation_.set(map_generation_.value() + 1);
        return;
    }
    map_preview_zoom_ = static_cast<unsigned>(zoom);
    map_message_ = "Zoom saved when pack is selected";
    map_generation_.set(map_generation_.value() + 1);
}
void BaseViewModel::cancel_map_download() {
    if (!map_job_.valid() || map_deleting_) return;
    map_progress_.cancel = true;
    map_message_ = "Pausing download...";
    map_generation_.set(map_generation_.value() + 1);
}
void BaseViewModel::delete_map_pack(unsigned index) {
    if (map_job_.valid() || index != map_pack_cursor_ || index >= platform::maps::pack_count()) return;
    map_deleting_ = true;
    map_download_pack_ = index;
    map_message_ = "Deleting map files...";
    try { map_job_ = std::async(std::launch::async, platform::maps::erase, index); }
    catch (const std::system_error&) { map_deleting_ = false; map_message_ = "Delete worker unavailable"; }
    map_generation_.set(map_generation_.value() + 1);
}
void BaseViewModel::show_pineapple_page() {
    station_inventory_entry_ = false;
    deauth_entry_ = false;
    csa_entry_ = false;
    raw_session_ = false;
    remote_session_ = false;
    pineapple_session_ = true;
    wifi_view_ = 11;
    wifi_scan_details_expanded_ = true;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    if (wifi_scan_running_) stop_wifi_capture();
    // Raw collection may already have built candidates. Preserve that static list;
    // D/Restart remains the explicit way to clear it and begin fresh detection.
    if (pineapple_items_.empty()) start_wifi_scan();
    else { wifi_scan_error_.clear(); publish_wifi_scan(); }
}
void BaseViewModel::show_geofences_page() {
    geofence_cursor_ = 0;
    geofence_details_ = geofence_editing_ = false;
    geofence_message_.clear();
    model_.set_current_page(model::AppPage::Geofences);
    publish_navigation();
    geofence_generation_.set(geofence_generation_.value() + 1);
}
void BaseViewModel::move_geofence(int direction) {
    if (!direction) return;
    if (geofence_details_)
        geofence_field_ = (geofence_field_ + (direction < 0 ? 5 : 1)) % 6;
    else geofence_cursor_ = (geofence_cursor_ + (direction < 0 ? model::kMaxGeofences - 1 : 1)) %
                            model::kMaxGeofences;
    geofence_generation_.set(geofence_generation_.value() + 1);
}
void BaseViewModel::select_geofence() {
    if (!geofence_details_) {
        const auto& fence = model_.geofences()[geofence_cursor_];
        geofence_fields_ = {fence.name, fence.name.empty() ? "" : geofence_coordinate_text(fence.latitude_e7),
                            fence.name.empty() ? "" : geofence_coordinate_text(fence.longitude_e7),
                            fence.name.empty() ? "0.100" : geofence_radius_text(fence.radius_feet)};
        geofence_enabled_draft_ = fence.name.empty() || fence.enabled;
        geofence_field_ = 0;
        geofence_details_ = true;
        geofence_message_.clear();
    } else if (geofence_field_ < 4) {
        geofence_input_backup_ = geofence_fields_[geofence_field_];
        geofence_editing_ = true;
    } else if (geofence_field_ == 4) geofence_enabled_draft_ = !geofence_enabled_draft_;
    else {
        model::Geofence fence;
        fence.name = geofence_fields_[0];
        fence.enabled = geofence_enabled_draft_;
        if (!model::parse_geofence_coordinate(geofence_fields_[1], true, fence.latitude_e7) ||
            !model::parse_geofence_coordinate(geofence_fields_[2], false, fence.longitude_e7) ||
            !model::parse_geofence_radius(geofence_fields_[3], fence.radius_feet) ||
            !model::valid_geofence(fence)) geofence_message_ = "Check name, coordinates and radius";
        else if (!model_.save_geofence(geofence_cursor_, fence)) geofence_message_ = "Could not save geofence";
        else {
            geofence_cache_valid_ = false;
            geofence_details_ = false;
            geofence_message_ = "Geofence saved";
        }
    }
    geofence_generation_.set(geofence_generation_.value() + 1);
}
void BaseViewModel::mark_geofence_here() {
    int32_t lat{}, lon{};
    if (!gps_session_.position(lat, lon)) geofence_message_ = "GPS fix required to mark here";
    else {
        if (!geofence_details_) select_geofence();
        geofence_fields_[1] = geofence_coordinate_text(lat);
        geofence_fields_[2] = geofence_coordinate_text(lon);
        if (geofence_fields_[0].empty()) geofence_fields_[0] = "Fence " + std::to_string(geofence_cursor_ + 1);
        geofence_field_ = 0;
        geofence_message_ = "Center marked; name and save";
    }
    geofence_generation_.set(geofence_generation_.value() + 1);
}
void BaseViewModel::geofence_key(uint32_t key) {
    if (!geofence_editing_ || geofence_field_ >= 4) return;
    auto& value = geofence_fields_[geofence_field_];
    if (key == LV_KEY_ESC) { value = geofence_input_backup_; geofence_editing_ = false; }
    else if (key == LV_KEY_ENTER) geofence_editing_ = false;
    else if (key == LV_KEY_DEL) value.clear();
    else if (key == LV_KEY_BACKSPACE) { if (!value.empty()) value.pop_back(); }
    else if (geofence_field_ >= 1 && geofence_field_ <= 2 &&
             (key == 's' || key == 'S')) {
        if (!value.empty() && value.front() == '-') value.erase(0, 1);
        else value.insert(0, 1, '-');
    }
    else if (key >= 32 && key <= 126 && value.size() < (geofence_field_ == 0 ? 32u : 16u) &&
             (geofence_field_ == 0 || std::string("0123456789-.").find(static_cast<char>(key)) != std::string::npos))
        value.push_back(static_cast<char>(key));
    geofence_generation_.set(geofence_generation_.value() + 1);
}
void BaseViewModel::geofence_back() {
    if (geofence_details_) {
        geofence_details_ = false;
        geofence_message_.clear();
        geofence_generation_.set(geofence_generation_.value() + 1);
    } else show_dashboard_page();
}
bool BaseViewModel::delete_selected_geofence() {
    const bool removed = model_.delete_geofence(geofence_cursor_);
    geofence_message_ = removed ? "Geofence deleted" : "Could not delete geofence";
    if (removed) { geofence_cache_valid_ = false; geofence_details_ = false; }
    geofence_generation_.set(geofence_generation_.value() + 1);
    return removed;
}
std::optional<model::GeofenceHit> BaseViewModel::geofence_at(int32_t lat, int32_t lon) const {
    if (!geofence_cache_valid_ || lat != geofence_cache_lat_ || lon != geofence_cache_lon_) {
        geofence_cache_ = model::nearest_geofence(model_.geofences(), lat, lon);
        geofence_cache_lat_ = lat;
        geofence_cache_lon_ = lon;
        geofence_cache_valid_ = true;
    }
    return geofence_cache_;
}
std::optional<model::GeofenceHit> BaseViewModel::current_geofence() const {
    int32_t lat{}, lon{};
    return gps_session_.position(lat, lon) ? geofence_at(lat, lon) : std::nullopt;
}
std::string BaseViewModel::geofence_status_label() const {
    const bool configured = std::any_of(model_.geofences().begin(), model_.geofences().end(),
        [](const auto& fence) { return fence.enabled && model::valid_geofence(fence); });
    if (!configured) return "GF OFF";
    int32_t lat{}, lon{};
    if (!gps_session_.position(lat, lon)) return "GF GPS WAIT";
    const auto hit = geofence_at(lat, lon);
    if (!hit) return "GF OFF";
    return std::string(hit->inside ? "IN " : "OUT ") +
        model::geofence_distance_label(hit->distance_feet) + " " +
        screen_name(model_.geofences()[hit->index].name).substr(0, 8);
}

void BaseViewModel::show_gps_tool(GpsTool tool) {
    bluetooth_session_.stop();
    bluetooth_seen_.clear();
    wardrive_channels_.clear();
    wardrive_sightings_.clear();
    wardrive_route_.clear();
    wardrive_route_gap_ = true;
    wardrive_map_points_.clear();
    wardrive_plotted_.clear();
    wardrive_view_ = 0;
    wardrive_channel_offset_ = 0;
    wardrive_assignment_index_ = 0;
    wardrive_assignment_channel_page_ = 0;
    gps_log_.reset();
    stop_wifi_capture();
    gps_tool_ = tool;
    wardrive_session_ = tool == GpsTool::Wardrive;
    gps_tool_message_ = gps_id_.empty() ? "Enable a GPS receiver in Device > Radio setup" :
                        tool == GpsTool::Info ? "Live receiver information" : "Enter to start recording";
    if (gnss_backup_ready_)
        gps_tool_message_ = tool == GpsTool::Info ? "GPS asleep; press W to wake" :
                            "GPS asleep; GPS Status > W to wake";
    gps_file_name_.clear();
    bluetooth_message_.clear();
    gps_sample_tick_ = 0;
    if (wardrive_session_ && !gnss_backup_ready_) {
        raw_session_ = false;
        remote_session_ = false;
        pineapple_session_ = false;
        const auto wifi_warning = wardrive_wifi_warning();
        if (wifi_warning.empty()) {
            start_wifi_scan(true);
            if (!wifi_scan_error_.empty()) gps_tool_message_ = wifi_scan_error_;
        } else gps_tool_message_ = wifi_warning;
    }
    model_.set_current_page(model::AppPage::GpsTool);
    publish_navigation();
    if (wardrive_session_ && !gnss_backup_ready_) toggle_gps_recording();
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
std::string BaseViewModel::gps_receiver_name() const {
    for (const auto& radio : radio_list_.devices)
        if (radio.kind == "GPS" && radio.id == gps_id_)
            return radio.name + (radio.product.empty() ? "" : " / " + radio.product);
    return gps_id_.empty() ? "No receiver" : "Selected receiver";
}
void BaseViewModel::toggle_gps_recording() {
    if (gps_tool_ == GpsTool::Info) return;
    const auto* bluetooth_radio = collection_bluetooth_radio();
    const bool bluetooth_available = bluetooth_radio != nullptr;
    if (gps_log_.active()) {
        bluetooth_session_.stop();
        bluetooth_message_.clear();
        const auto count = gps_log_.count();
        gps_log_.stop();
        if (wardrive_session_) stop_wifi_capture();
        gps_tool_message_ = "Saved " + std::to_string(count) + " records";
    } else if (gps_id_.empty()) {
        gps_tool_message_ = "Enable a GPS receiver in Device > Radio setup";
    } else if (gnss_backup_ready_) {
        gps_tool_message_ = "GPS asleep; GPS Status > W to wake";
    } else {
        if (wardrive_session_ && !wifi_scan_running_ && wardrive_wifi_warning().empty()) start_wifi_scan();
        if (wardrive_session_ && !wifi_scan_running_ && !bluetooth_available) {
            gps_tool_message_ = wifi_scan_error_.empty() ? wardrive_wifi_warning() : wifi_scan_error_;
            gps_tool_generation_.set(gps_tool_generation_.value() + 1);
            return;
        }
        std::string error;
        if (gps_log_.start(gps_tool_ == GpsTool::Track ? platform::gps::LogKind::Track :
                           platform::gps::LogKind::Wardrive, model_.reserve_mib(), error)) {
            if (gps_tool_ == GpsTool::Wardrive) {
                bluetooth_seen_.clear();
                wardrive_channels_.clear();
                wardrive_channel_offset_ = 0;
                wardrive_sightings_.clear();
                wardrive_route_.clear();
                wardrive_route_gap_ = true;
                wardrive_map_points_.clear();
                wardrive_plotted_.clear();
            }
            gps_file_name_ = gps_log_.path().filename().string();
            gps_tool_message_ = "Recording; waiting for GPS fix";
            gps_sample_tick_ = 0;
            if (gps_tool_ == GpsTool::Wardrive) {
                bluetooth_message_ = "Enable Bluetooth in Device";
                if (bluetooth_available)
                    bluetooth_message_ = bluetooth_session_.start(bluetooth_radio->name) ?
                        "" : "Bluetooth scan unavailable";
            }
        } else gps_tool_message_ = error;
    }
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::update_gps_tool() {
    if (model_.current_page() != model::AppPage::GpsTool) return;
    if (wardrive_session_ && gps_log_.active()) {
        std::string bluetooth_state;
        const auto before = bluetooth_seen_.size();
        for (const auto& item : bluetooth_session_.poll(bluetooth_state)) {
            int32_t lat{}, lon{};
            if (!gps_session_.position(lat, lon)) continue;
            if (geofence_blocks(lat, lon)) continue;
            if (!gps_log_.bluetooth_device(item.address, item.name, item.rssi,
                                            item.address_type, lat, lon)) {
                bluetooth_session_.stop();
                gps_tool_message_ = "GPS file write failed";
                break;
            }
            if (bluetooth_seen_.insert(item.address).second)
                add_wardrive_sighting(true, item.name, item.address);
            add_wardrive_map_point(true, item.address, lat, lon);
        }
        if (!bluetooth_state.empty() && bluetooth_state != "Scanning")
            bluetooth_message_ = bluetooth_state;
        if (bluetooth_seen_.size() != before)
            gps_tool_generation_.set(gps_tool_generation_.value() + 1);
    }
    const auto now = lv_tick_get();
    if (gps_sample_tick_ && lv_tick_elaps(gps_sample_tick_) < 1000) return;
    gps_sample_tick_ = now;
    int32_t lat{}, lon{};
    const bool fix = gps_session_.position(lat, lon);
    bool cluster_ble_active = false;
    if (wardrive_session_ && wifi_scan_running_) {
        std::lock_guard<std::mutex> lock(cluster_mutex_);
        cluster_ble_active = std::any_of(cluster_nodes_.begin(), cluster_nodes_.end(),
            [](const auto& node) { return node.ble_assigned; });
    }
    if (gps_log_.active() && fix) {
        if (wardrive_session_) {
            if (geofence_blocks(lat, lon)) wardrive_route_gap_ = true;
            else {
                if (wardrive_route_.size() == 2048) wardrive_route_.pop_front();
                wardrive_route_.push_back({lat, lon, false, wardrive_route_gap_});
                wardrive_route_gap_ = false;
            }
        }
        bool written = true;
        if (gps_tool_ == GpsTool::Track) written = gps_log_.position(lat, lon);
        if (!written) gps_tool_message_ = "GPS file write failed";
        else if (gps_tool_ == GpsTool::Track)
            gps_tool_message_ = "Recording precise GPS coordinates";
        else if (wifi_scan_running_ && (bluetooth_session_.active() || cluster_ble_active))
            gps_tool_message_ = "Recording WiFi + Bluetooth";
        else if (wifi_scan_running_ && cluster_link_active_)
            gps_tool_message_ = "Core on; node BLE if assigned";
        else if (wifi_scan_running_)
            gps_tool_message_ = "WiFi only: " + bluetooth_message_;
        else if (bluetooth_session_.active())
            gps_tool_message_ = "Recording Bluetooth; WiFi unavailable";
        else gps_tool_message_ = "Collection adapters unavailable";
    } else if (gps_log_.active()) {
        if (wardrive_session_) wardrive_route_gap_ = true;
        gps_tool_message_ = "Recording; waiting for GPS fix";
    }
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}void BaseViewModel::add_wardrive_sighting(bool bluetooth, const std::string& name, const std::string& address) {
    if (wardrive_sightings_.size() == 16) wardrive_sightings_.pop_front();
    wardrive_sightings_.push_back({bluetooth, name, address});
}
void BaseViewModel::add_wardrive_map_point(bool bluetooth, const std::string& address, int32_t lat, int32_t lon) {
    if (!wardrive_plotted_.insert((bluetooth ? "bt:" : "wifi:") + address).second) return;
    if (wardrive_map_points_.size() == 1024) wardrive_map_points_.pop_front();
    wardrive_map_points_.push_back({lat, lon, bluetooth});
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::process_cluster_records() {
    std::vector<platform::cluster::PendingRecord> incoming;
    {
        std::lock_guard<std::mutex> lock(cluster_mutex_);
        incoming.swap(incoming_cluster_records_);
    }
    if (incoming.empty()) return;
    for (const auto& pending : incoming) {
        const auto& item = pending.observation;
        int32_t lat{}, lon{};
        Delivery::Status status = Delivery::Status::RejectedGps;
        if (!gps_session_.position(lat, lon)) {
            status = Delivery::Status::RejectedGps;
        } else if (geofence_blocks(lat, lon)) {
            status = Delivery::Status::RejectedGeofence;
        } else if (!gps_log_.active()) {
            status = Delivery::Status::RejectedStorage;
        } else {
            const auto before = gps_log_.count();
            const auto address = platform::cluster::mac_string(item.address);
            const auto frequency = platform::cluster::frequency_mhz(item.kind, item.channel);
            const bool bluetooth = item.kind == platform::cluster::Kind::Ble;
            const bool written = bluetooth ?
                gps_log_.bluetooth_device(address, item.name, item.rssi, "unknown", lat, lon) :
                gps_log_.access_point(address, item.name, item.channel, frequency, item.rssi,
                                      item.security, lat, lon);
            if (!written || (item.reliable && !gps_log_.sync())) {
                status = Delivery::Status::RejectedStorage;
                gps_tool_message_ = "Cluster log write failed";
            } else if (gps_log_.count() == before) {
                status = Delivery::Status::SuppressedObservation;
            } else {
                status = Delivery::Status::Persisted;
                if (bluetooth) {
                    if (bluetooth_seen_.insert(address).second)
                        add_wardrive_sighting(true, item.name, address);
                    add_wardrive_map_point(true, address, lat, lon);
                } else {
                    if (wardrive_channels_.observe(address, frequency, true))
                        add_wardrive_sighting(false, item.name, address);
                    add_wardrive_map_point(false, address, lat, lon);
                }
            }
        }
        if (item.reliable && (status == Delivery::Status::Persisted ||
                              status == Delivery::Status::SuppressedObservation ||
                              status == Delivery::Status::RejectedGeofence) &&
            !cluster_receipts_.append({item.source, item.record_id, status})) {
            status = Delivery::Status::RejectedStorage;
            gps_tool_message_ = "Cluster receipt write failed";
        }
        std::lock_guard<std::mutex> lock(cluster_mutex_);
        if (cluster_completions_.size() < 128)
            cluster_completions_.push_back({pending.ticket, status});
    }
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::toggle_wardrive_view() {
    if (gps_tool_ != GpsTool::Wardrive) return;
    wardrive_view_ = (wardrive_view_ + 1) % 4;
    if (wardrive_view_ == 3) wardrive_assignment_channel_page_ = 0;
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::scroll_wardrive_channels(int direction) {
    if (gps_tool_ != GpsTool::Wardrive || wardrive_view_ != 2) return;
    const auto count = wardrive_channels_.distribution().size();
    const auto maximum = count > 5 ? count - 5 : 0;
    if (direction > 0 && wardrive_channel_offset_ < maximum) ++wardrive_channel_offset_;
    else if (direction < 0 && wardrive_channel_offset_) --wardrive_channel_offset_;
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
std::vector<BaseViewModel::WardriveRadioAssignment> BaseViewModel::wardrive_radio_assignments() const {
    std::vector<WardriveRadioAssignment> result;
    {
        std::lock_guard<std::mutex> lock(wardrive_plan_mutex_);
        result = wardrive_radio_assignments_;
    }
    std::lock_guard<std::mutex> lock(cluster_mutex_);
    if (!cluster_link_name_.empty())
        result.push_back({cluster_link_name_,
                          cluster_link_active_ ?
                              (model_.cluster_encryption() ? "ENC" : "LISTEN") : "OFFLINE",
                          {platform::cluster::ControlFrequencyMHz}, "CORE LINK",
                          cluster_link_mac_});
    static constexpr unsigned psc[] = {5, 21, 37, 53, 69, 85, 101, 117,
                                       133, 149, 165, 181, 197, 213, 229};
    for (const auto& node : cluster_nodes_) {
        WardriveRadioAssignment item;
        item.interface_name = platform::cluster::mac_string(node.mac);
        item.role = node.external_6g ? "PAGER NODE" : "C5 NODE";
        item.state = node.external_6g ? "6 GHz / scan only" :
                     node.applied ? (node.ble_assigned ? "ASSIGNED + BLE" : "ASSIGNED") :
                                    "ASSIGNING";
        item.rssi = node.rssi;
        item.age_ms = node.age_ms;
        item.observations = node.observations;
        if (node.external_6g)
            for (const auto channel : psc)
                item.frequencies.push_back(platform::cluster::frequency_mhz(
                    platform::cluster::Kind::Wifi6, static_cast<int>(channel)));
        else for (unsigned index = node.first;
                  index <= node.last && index < platform::cluster::scan_channels().size(); ++index)
            item.frequencies.push_back(static_cast<unsigned>(platform::cluster::frequency_mhz(
                platform::cluster::Kind::Wifi,
                platform::cluster::scan_channels()[index])));
        result.push_back(std::move(item));
    }
    return result;
}
std::string BaseViewModel::wardrive_link_state() const {
    if (model_.wardrive_mode() == model::WardriveMode::Local) return "LOCAL ONLY";
    std::lock_guard<std::mutex> lock(cluster_mutex_);
    if (cluster_link_active_)
        return "CORE " + cluster_link_name_ +
               (model_.cluster_encryption() ? " CH6 ENC" : " CH6");
    if (!cluster_link_error_.empty()) return cluster_link_error_;
    return "CORE LINK WAIT";
}
unsigned BaseViewModel::wardrive_node_count() const {
    std::lock_guard<std::mutex> lock(cluster_mutex_);
    return cluster_link_active_ ? static_cast<unsigned>(cluster_nodes_.size()) : 0;
}
std::size_t BaseViewModel::wardrive_assignment_index() const {
    const auto assignments = wardrive_radio_assignments();
    return assignments.empty() ? 0 : std::min(wardrive_assignment_index_, assignments.size() - 1);
}
std::size_t BaseViewModel::wardrive_assignment_channel_page() const {
    const auto assignments = wardrive_radio_assignments();
    if (assignments.empty()) return 0;
    const auto index = std::min(wardrive_assignment_index_, assignments.size() - 1);
    auto frequencies = assignments[index].frequencies;
    std::sort(frequencies.begin(), frequencies.end());
    frequencies.erase(std::unique(frequencies.begin(), frequencies.end()), frequencies.end());
    const auto pages = std::max<std::size_t>(1, (frequencies.size() + 2) / 3);
    return std::min(wardrive_assignment_channel_page_, pages - 1);
}
void BaseViewModel::scroll_wardrive_assignment(int direction) {
    if (gps_tool_ != GpsTool::Wardrive || wardrive_view_ != 3 || !direction) return;
    const auto count = wardrive_radio_assignments().size();
    if (!count) wardrive_assignment_index_ = 0;
    else {
        const auto current = std::min(wardrive_assignment_index_, count - 1);
        wardrive_assignment_index_ = direction < 0 ? (current + count - 1) % count :
                                                     (current + 1) % count;
    }
    wardrive_assignment_channel_page_ = 0;
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::scroll_wardrive_assignment_channels(int direction) {
    if (gps_tool_ != GpsTool::Wardrive || wardrive_view_ != 3 || !direction) return;
    const auto assignments = wardrive_radio_assignments();
    if (assignments.empty()) { wardrive_assignment_channel_page_ = 0; return; }
    const auto index = std::min(wardrive_assignment_index_, assignments.size() - 1);
    auto frequencies = assignments[index].frequencies;
    std::sort(frequencies.begin(), frequencies.end());
    frequencies.erase(std::unique(frequencies.begin(), frequencies.end()), frequencies.end());
    const auto pages = std::max<std::size_t>(1, (frequencies.size() + 2) / 3);
    const auto current = std::min(wardrive_assignment_channel_page_, pages - 1);
    wardrive_assignment_channel_page_ = direction < 0 ?
        (current + pages - 1) % pages : (current + 1) % pages;
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::remote_move(int direction) {
    if (remote_view_ == 2) {
        if (direction < 0) remote_detail_tab_ = (remote_detail_tab_ + 2) % 3;
        else if (direction > 0) remote_detail_tab_ = (remote_detail_tab_ + 1) % 3;
    } else if (remote_view_ == 1) {
        if (direction < 0) remote_operation_cursor_ = 0;
        else if (direction > 0) remote_operation_cursor_ = 1;
    } else if (remote_view_ == 0) {
        if (direction < 0 && remote_cursor_) --remote_cursor_;
        else if (direction > 0 && remote_cursor_ + 1 < remote_store_.size()) ++remote_cursor_;
    }
    publish_remote();
}
void BaseViewModel::remote_open_details() {
    if (remote_cursor_ >= remote_store_.size()) return;
    if (remote_view_ == 0) { remote_view_ = 1; remote_operation_cursor_ = 0; }
    else if (remote_view_ == 1) {
        if (remote_operation_cursor_ == 0) { remote_view_ = 2; remote_detail_tab_ = 0; }
        else begin_remote_fox_hunt();
    }
    publish_remote();
}
void BaseViewModel::remote_back() {
    if (remote_view_ == 3) { fox_hunt_.reset(); fox_target_ = FoxTarget::None; wifi_hop_tick_ = 0; }
    remote_view_ = remote_view_ == 1 ? 0 : 1;
    remote_message_.clear();
    publish_remote();
}

// ---------------------------------------------------------------------------
// Remote ID broadcast (fake fleet TX)
// ---------------------------------------------------------------------------
namespace {
uint32_t rid_bcast_rng(void) {
    static thread_local std::mt19937 engine{std::random_device{}()};
    return engine();
}
uint64_t rid_bcast_now_us() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
uint32_t rid_bcast_now_ms() { return static_cast<uint32_t>(rid_bcast_now_us() / 1000ULL); }
// Forward Web Mercator, matching the tile math on the Remote ID screens.
void rid_bcast_center_pixels(int32_t lat_e7, int32_t lon_e7, unsigned zoom,
                             double& x, double& y) {
    const double world = 256.0 * (1u << zoom);
    const double latitude = std::clamp(static_cast<double>(lat_e7) / 1e7, -85.05112878, 85.05112878) *
                            3.141592653589793 / 180.0;
    x = world * (static_cast<double>(lon_e7) / 1e7 + 180.0) / 360.0;
    y = world * (1.0 - std::asinh(std::tan(latitude)) / 3.141592653589793) / 2.0;
}
}  // namespace

uint32_t BaseViewModel::rid_bcast_clock_ms() const { return rid_bcast_now_ms(); }

void BaseViewModel::show_rid_broadcast_page() {
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    bluetooth_hci_retries_ = 0;
    remote_session_ = false;
    raw_session_ = false;
    pineapple_session_ = false;
    deauth_entry_ = false;
    csa_entry_ = false;
    stop_wifi_capture();
    rid_bcast_message_ = rid_bcast_fleet_count_
        ? "Broadcasting " + std::to_string(rid_bcast_fleet_count_) + " fake aircraft"
        : "Place drones or add 5 at your GPS position";
    if (rid_bcast_fleet_count_ && !rid_bcast_paused_) rid_bcast_start_tx();
    model_.set_current_page(model::AppPage::RidBroadcast);
    publish_navigation();
    rid_bcast_notify();
}

bool BaseViewModel::rid_bcast_start_tx() {
    if (rid_bcast_tx_running_) return true;
    // A failed worker has exited but remains joinable until the UI retries.
    if (rid_bcast_tx_thread_.joinable()) rid_bcast_tx_thread_.join();
    rid_bcast_tx_error_ = false;
    const auto warning = collection_warning(model::RadioRequirement::Monitor);
    if (!warning.empty()) { rid_bcast_message_ = warning; return false; }
    // The fake fleet owns the capture socket; any sniffer hop must stop first.
    if (wifi_scan_running_) stop_wifi_capture();
    const auto tune = tune_monitor_recoverable(platform::ridtx::kRidFrequencyMhz);
    if (!tune.empty()) { rid_bcast_message_ = "Tune RID channel failed"; return false; }
    const auto acquired = acquire_monitor_capture();
    if (acquired.fd < 0) {
        rid_bcast_message_ = acquired.error.empty() ? "Monitor capture unavailable" : acquired.error;
        return false;
    }
    rid_bcast_tx_stop_ = false;
    rid_bcast_frames_sent_ = 0;
    rid_bcast_frames_dropped_ = 0;
    rid_bcast_tx_running_ = true;
    try {
        rid_bcast_tx_thread_ = std::thread([this, fd = acquired.fd] { run_rid_bcast_tx(fd); });
    } catch (const std::system_error&) {
        close(acquired.fd);
        rid_bcast_tx_running_ = false;
        rid_bcast_message_ = "Unable to start RID broadcast";
        return false;
    }
    rid_bcast_message_ = "Broadcasting on channel " + std::to_string(platform::ridtx::kRidChannel);
    return true;
}

void BaseViewModel::run_rid_bcast_tx(int fd) {
    // Each drone emits one RID beacon per second; slot phase staggers fleets
    // so 8 drones do not burst in the same tick. The helper's TX scheduler
    // owns the radio, so a short chunked sleep keeps stop latency low.
    std::array<platform::ridtx::FakeDrone, platform::ridtx::kMaxDrones> fleet{};
    std::array<uint32_t, platform::ridtx::kMaxDrones> next_due{};
    std::array<uint32_t, platform::ridtx::kMaxDrones> seen_start{};
    uint8_t frame[platform::ridtx::kRadiotapLength + platform::ridtx::kMaxFrameLength];
    unsigned hard_errors = 0;
    while (!rid_bcast_tx_stop_.load()) {
        {
            std::lock_guard<std::mutex> lock(rid_bcast_fleet_mutex_);
            fleet = rid_bcast_fleet_;
        }
        if (!rid_bcast_paused_) {
            const uint32_t now_ms = rid_bcast_now_ms();
            for (size_t slot = 0; slot < fleet.size(); ++slot) {
                auto& drone = fleet[slot];
                if (!drone.in_use) { seen_start[slot] = 0; continue; }
                if (seen_start[slot] != drone.started_ms) {
                    seen_start[slot] = drone.started_ms;
                    next_due[slot] = drone.started_ms + static_cast<uint32_t>(slot) * 125U;
                }
                if (now_ms < next_due[slot]) continue;
                next_due[slot] = now_ms + 1000U;
                const auto telemetry = platform::ridtx::compute_telemetry(drone, now_ms);
                const size_t length = platform::ridtx::build_monitor_frame(
                    drone, telemetry, rid_bcast_now_us(), frame, sizeof(frame));
                if (!length) continue;
                const ssize_t sent = ::send(fd, frame, length, MSG_DONTWAIT);
                if (sent < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) {
                        rid_bcast_frames_dropped_.fetch_add(1);
                        continue;
                    }
                    if (++hard_errors >= 5U) {
                        rid_bcast_tx_error_ = true;
                        rid_bcast_tx_stop_ = true;
                    }
                } else {
                    hard_errors = 0;
                    rid_bcast_frames_sent_.fetch_add(1);
                    drone.sequence = static_cast<uint16_t>((drone.sequence + 1) & 0x0FFF);
                    drone.message_counter = static_cast<uint8_t>((drone.message_counter + 1) & 0x0F);
                    std::lock_guard<std::mutex> lock(rid_bcast_fleet_mutex_);
                    if (rid_bcast_fleet_[slot].in_use &&
                        rid_bcast_fleet_[slot].started_ms == drone.started_ms) {
                        rid_bcast_fleet_[slot].sequence = drone.sequence;
                        rid_bcast_fleet_[slot].message_counter = drone.message_counter;
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    close(fd);
    rid_bcast_tx_running_ = false;
}

void BaseViewModel::rid_bcast_stop_tx() {
    rid_bcast_tx_stop_ = true;
    if (rid_bcast_tx_thread_.joinable()) rid_bcast_tx_thread_.join();
    rid_bcast_tx_running_ = false;
}

void BaseViewModel::rid_bcast_back() {
    if (rid_bcast_placing_) { rid_bcast_placing_ = false; rid_bcast_notify(); return; }
    rid_bcast_stop_tx();
    show_dashboard_page();
}

void BaseViewModel::rid_bcast_move_tool(int direction) {
    const auto count = static_cast<size_t>(RidBcastTool::Count);
    rid_bcast_tool_cursor_ = (rid_bcast_tool_cursor_ + (direction < 0 ? count - 1 : 1)) % count;
    rid_bcast_notify();
}

void BaseViewModel::rid_bcast_run_tool() {
    const auto tool = static_cast<RidBcastTool>(rid_bcast_tool_cursor_);
    switch (tool) {
        case RidBcastTool::PlaceAtCursor:
            rid_bcast_placing_ = true;
            rid_bcast_message_ = "Move the crosshair, Enter drops a drone";
            break;
        case RidBcastTool::AddFiveAtGps: {
            int32_t lat{}, lon{};
            if (!rid_bcast_position(lat, lon)) { rid_bcast_message_ = "GPS fix needed first"; break; }
            size_t added = 0;
            {
                std::lock_guard<std::mutex> lock(rid_bcast_fleet_mutex_);
                for (unsigned i = 0; i < 5; ++i) {
                    size_t index = 0;
                    if (!platform::ridtx::add_drone(rid_bcast_fleet_.data(), &rid_bcast_fleet_count_,
                            rid_bcast_fleet_.size(), lat, lon, rid_bcast_now_ms(),
                            rid_bcast_rng, &index))
                        break;
                    ++added;
                }
            }
            if (!added) rid_bcast_message_ = "Fleet is full (8 drones)";
            else {
                rid_bcast_message_ = "Added " + std::to_string(added) + " fake aircraft";
                if (!rid_bcast_paused_) rid_bcast_start_tx();  // failure path sets its own message
            }
            break;
        }
        case RidBcastTool::DeleteLast: {
            bool removed = false;
            {
                std::lock_guard<std::mutex> lock(rid_bcast_fleet_mutex_);
                for (size_t slot = rid_bcast_fleet_.size(); slot-- > 0;) {
                    if (rid_bcast_fleet_[slot].in_use) {
                        platform::ridtx::remove_drone_at(rid_bcast_fleet_.data(),
                            &rid_bcast_fleet_count_, rid_bcast_fleet_.size(), slot);
                        removed = true;
                        break;
                    }
                }
            }
            rid_bcast_message_ = removed ? "Removed last drone" : "Fleet is empty";
            if (removed && rid_bcast_fleet_count_ == 0) {
                rid_bcast_stop_tx();
                rid_bcast_paused_ = false;
            }
            break;
        }
        case RidBcastTool::ToggleTx: {
            if (!rid_bcast_fleet_count_) { rid_bcast_message_ = "Add a drone first"; break; }
            const bool was_running = rid_bcast_tx_running_;
            if (!rid_bcast_tx_running_) {
                rid_bcast_paused_ = false;
                if (!rid_bcast_start_tx()) break;
            } else rid_bcast_paused_ = !rid_bcast_paused_;
            rid_bcast_message_ = rid_bcast_paused_ ? "TX paused (drones kept)" :
                                 was_running ? "TX resumed" : "TX started";
            break;
        }
        case RidBcastTool::ClearFleet: {
            rid_bcast_stop_tx();
            {
                std::lock_guard<std::mutex> lock(rid_bcast_fleet_mutex_);
                platform::ridtx::clear_fleet(rid_bcast_fleet_.data(), &rid_bcast_fleet_count_,
                    rid_bcast_fleet_.size());
            }
            rid_bcast_paused_ = false;
            rid_bcast_tx_error_ = false;
            rid_bcast_message_ = "Fleet cleared";
            break;
        }
        case RidBcastTool::Count:
            break;
    }
    rid_bcast_notify();
}

void BaseViewModel::rid_bcast_zoom(int direction) {
    const int next = static_cast<int>(rid_bcast_zoom_) + (direction < 0 ? -1 : 1);
    rid_bcast_zoom_ = static_cast<unsigned>(std::clamp(next, 13, 19));
    rid_bcast_notify();
}

void BaseViewModel::rid_bcast_move_cursor(int dx, int dy, bool fast) {
    const int step = fast ? 6 : 1;
    const int limit = platform::ridtx::kMapViewport - 1;
    rid_bcast_cursor_px_ = std::clamp(rid_bcast_cursor_px_ + dx * step, 0, limit);
    rid_bcast_cursor_py_ = std::clamp(rid_bcast_cursor_py_ + dy * step, 0, limit);
    rid_bcast_notify();
}

void BaseViewModel::rid_bcast_place_drop() {
    int32_t lat{}, lon{};
    if (!rid_bcast_position(lat, lon)) {
        rid_bcast_message_ = "GPS fix needed to place";
        rid_bcast_notify();
        return;
    }
    double center_x = 0.0, center_y = 0.0;
    rid_bcast_center_pixels(lat, lon, rid_bcast_zoom_, center_x, center_y);
    const auto spot = platform::ridtx::pixel_to_lat_lon(center_x, center_y,
        rid_bcast_cursor_px_, rid_bcast_cursor_py_, rid_bcast_zoom_);
    if (!spot.valid) { rid_bcast_message_ = "Spot off the map"; rid_bcast_notify(); return; }
    size_t index = 0;
    {
        std::lock_guard<std::mutex> lock(rid_bcast_fleet_mutex_);
        if (!platform::ridtx::add_drone(rid_bcast_fleet_.data(), &rid_bcast_fleet_count_,
                rid_bcast_fleet_.size(), spot.latitude_e7, spot.longitude_e7,
                rid_bcast_now_ms(), rid_bcast_rng, &index)) {
            rid_bcast_message_ = "Fleet is full (8 drones)";
            rid_bcast_notify();
            return;
        }
    }
    rid_bcast_message_ = "Drone placed at crosshair";
    if (!rid_bcast_paused_) rid_bcast_start_tx();
    rid_bcast_notify();
}

void BaseViewModel::begin_remote_fox_hunt() {
    const auto* aircraft = remote_store_.at(remote_cursor_);
    if (!aircraft) return;
    const auto found = std::find_if(wifi_frequencies_.begin(), wifi_frequencies_.end(), [&](unsigned mhz) {
        return platform::wireless::channel_number(static_cast<int>(mhz)) == aircraft->lastWifiChannel;
    });
    const bool wifi_target = wifi_scan_running_ && collection_warning(model::RadioRequirement::Monitor).empty() &&
        aircraft->lastWifiChannel && found != wifi_frequencies_.end();
    if (!wifi_target && !(remote_ble_active() && bluetooth_collection_warning().empty() &&
          (aircraft->transportMask & static_cast<uint8_t>(RemoteIdTransport::Bluetooth)))) {
        remote_message_ = "Aircraft radio unavailable"; return;
    }
    if (wifi_target && pcap_pinned_frequency() && pcap_pinned_frequency() != *found) {
        remote_message_ = "Stop target PCAP to change channel"; return;
    }
    fox_hunt_.begin(mac_text(aircraft->mac), wifi_target ? *found : 0);
    fox_target_ = FoxTarget::Aircraft;
    fox_label_ = aircraft->hasUasId ? aircraft->uasId : "Remote ID aircraft";
    fox_vendor_ = wifi_target ? "Wi-Fi Remote ID" : "Bluetooth Remote ID";
    remote_view_ = 3;
    remote_message_.clear();
    wifi_hop_tick_ = 0;
    wifi_tune_failed_frequency_ = 0;
    fox_ui_tick_ = lv_tick_get();
    if (wifi_target) advance_wifi_channel();
}
void BaseViewModel::show_recon_sessions_page() {
    bluetooth_evidence_.stop();
    stop_wifi_capture();
    bluetooth_session_.stop();
    bluetooth_hci_session_.stop();
    recon_files_ = platform::recon::list();
    recon_cursor_ = 0;
    recon_view_ = ReconView::Sessions;
    recon_message_ = recon_files_.empty() ? "No saved sessions. Press V during discovery or I for USB PCAP." :
                                              "Recorded lists are offline evidence";
    model_.set_current_page(model::AppPage::ReconSessions);
    publish_navigation();
    recon_generation_.set(recon_generation_.value() + 1);
}
void BaseViewModel::show_evidence_files_page(platform::evidence::Kind kind) {
    bluetooth_evidence_.stop();
    if (model_.current_page() == model::AppPage::LanHosts && !lan_offline_) lan_session_.stop();
    evidence_kind_ = kind;
    evidence_view_ = EvidenceView::Files;
    evidence_cursor_ = 0;
    evidence_files_ = platform::evidence::list(kind);
    evidence_message_ = evidence_files_.empty() ? "No saved evidence files" : "Enter to view; E exports to USB";
    model_.set_current_page(model::AppPage::EvidenceFiles);
    publish_navigation();
    evidence_generation_.set(evidence_generation_.value() + 1);
}
void BaseViewModel::evidence_refresh() {
    if (evidence_job_.valid()) return;
    if (evidence_view_ == EvidenceView::Drives) {
        evidence_drives_ = platform::portal::usb_devices();
        evidence_cursor_ = 0;
        evidence_message_ = evidence_drives_.empty() ? "Insert a USB drive and press R" : "Choose a USB drive";
        evidence_generation_.set(evidence_generation_.value() + 1);
        return;
    }
    evidence_files_ = platform::evidence::list(evidence_kind_);
    if (evidence_cursor_ >= evidence_files_.size()) evidence_cursor_ = 0;
    evidence_message_ = evidence_files_.empty() ? "No saved evidence files" : "Files refreshed";
    evidence_generation_.set(evidence_generation_.value() + 1);
}
void BaseViewModel::evidence_move(int direction) {
    if (evidence_job_.valid()) return;
    const auto count = evidence_view_ == EvidenceView::Drives ? evidence_drives_.size() :
                       evidence_view_ == EvidenceView::Files ? evidence_files_.size() : 0;
    if (!count) return;
    evidence_cursor_ = (evidence_cursor_ + count + (direction < 0 ? count - 1 : 1)) % count;
    evidence_generation_.set(evidence_generation_.value() + 1);
}
void BaseViewModel::evidence_select() {
    if (evidence_job_.valid()) return;
    if (evidence_view_ == EvidenceView::Files && evidence_cursor_ < evidence_files_.size()) {
        if (evidence_kind_ == platform::evidence::Kind::Bluetooth) {
            evidence_view_ = EvidenceView::Details;
            evidence_file_cursor_ = evidence_cursor_;
        } else {
            platform::evidence::LanSession session;
            std::string error;
            if (!platform::evidence::load_lan(evidence_files_[evidence_cursor_].name, session, error)) {
                evidence_message_ = error;
            } else {
                lan_session_.stop();
                lan_offline_ = true;
                lan_archive_partial_ = session.partial;
                lan_offline_interface_ = session.interface;
                lan_archive_label_ = evidence_files_[evidence_cursor_].name;
                lan_snapshot_ = std::move(session.snapshot);
                lan_view_ = LanView::Hosts;
                lan_cursor_ = 0;
                lan_filter_kind_ = LanFilter::All;
                lan_selected_ip_.clear();
                model_.set_current_page(model::AppPage::LanHosts);
                publish_navigation();
                lan_generation_.set(lan_generation_.value() + 1);
                return;
            }
        }
    } else if (evidence_view_ == EvidenceView::Drives && evidence_cursor_ < evidence_drives_.size() &&
               evidence_file_cursor_ < evidence_files_.size()) {
        const auto drive = evidence_drives_[evidence_cursor_];
        const auto file = evidence_files_[evidence_file_cursor_].name;
        const auto kind = evidence_kind_;
        evidence_message_ = "Exporting to USB...";
        try {
            evidence_job_ = std::async(std::launch::async, [drive, file, kind] {
                auto devices = platform::portal::usb_devices();
                const auto found = std::find_if(devices.begin(), devices.end(), [&](const auto& item) {
                    return item.interface == drive.interface && item.device_id == drive.device_id &&
                           item.disk_sequence == drive.disk_sequence;
                });
                if (found == devices.end()) return std::string("USB drive changed or removed");
                auto mounted = *found;
                const auto result = platform::portal::mount_usb(mounted);
                if (!result.ok) return result.message;
                if (mounted.read_only) return std::string("USB drive is read-only");
                std::string error;
                if (!platform::evidence::export_to_usb(kind, file, mounted.mount_path, error)) return error;
                return std::string("Exported to USB Marauder/") +
                    (kind == platform::evidence::Kind::Lan ? "lan" : "bluetooth");
            });
        } catch (const std::system_error&) { evidence_message_ = "USB export worker unavailable"; }
    }
    evidence_generation_.set(evidence_generation_.value() + 1);
}
void BaseViewModel::evidence_export() {
    if (evidence_job_.valid() || evidence_view_ == EvidenceView::Drives || evidence_files_.empty()) return;
    if (evidence_view_ == EvidenceView::Files) evidence_file_cursor_ = evidence_cursor_;
    evidence_drives_ = platform::portal::usb_devices();
    evidence_view_ = EvidenceView::Drives;
    evidence_cursor_ = 0;
    evidence_message_ = evidence_drives_.empty() ? "Insert a USB drive and press R" : "Choose a USB drive";
    evidence_generation_.set(evidence_generation_.value() + 1);
}
void BaseViewModel::evidence_back() {
    if (evidence_job_.valid()) return;
    if (evidence_view_ == EvidenceView::Files) show_dashboard_page();
    else {
        evidence_view_ = EvidenceView::Files;
        evidence_cursor_ = std::min(evidence_file_cursor_, evidence_files_.empty() ?
            std::size_t{0} : evidence_files_.size() - 1);
        evidence_generation_.set(evidence_generation_.value() + 1);
    }
}
std::string BaseViewModel::save_recon_session() {
    platform::recon::Session session;
    session.created = static_cast<std::int64_t>(std::time(nullptr));
    session.source = model_.current_page() == model::AppPage::BluetoothCapture ? "Bluetooth" : "Wi-Fi";
    session.adapter = session.source == "Bluetooth" ? bluetooth_adapter_name_ : wifi_scan_interface_;
    if (session.source == "Bluetooth") {
        for (const auto& record : bluetooth_devices_)
            session.bluetooth.push_back({record.observation.address, record.observation.name,
                record.observation.address_type, record.classification.type,
                record.classification.vendor, record.observation.rssi, record.sightings});
    } else {
        session.access_points = wifi_networks_;
        session.stations = stations_;
        session.probes = probe_requests_;
        std::set<int> channels;
        for (const auto& ap : session.access_points) if (ap.channel > 0) channels.insert(ap.channel);
        for (const auto& sta : session.stations) {
            const int channel = platform::wireless::channel_number(sta.frequency_mhz);
            if (channel > 0) channels.insert(channel);
        }
        session.channels.assign(channels.begin(), channels.end());
        if (pcap_capture_.active()) session.evidence_file =
            std::filesystem::path(pcap_capture_.path()).filename().string();
    }
    std::string name, error;
    if (!platform::recon::save(session, name, error)) return error;
    return "Recon session saved";
}
void BaseViewModel::recon_import_from_usb() {
    if (recon_job_.valid()) return;
    recon_view_ = ReconView::Drives;
    recon_cursor_ = 0;
    recon_message_ = "Finding USB storage...";
    recon_job_kind_ = ReconJobKind::Devices;
    try {
        recon_job_ = std::async(std::launch::async, [] {
            ReconJobResult result;
            result.devices = platform::portal::usb_devices();
            result.ok = true;
            result.message = result.devices.empty() ? "Insert a USB drive" : "Choose a USB drive";
            return result;
        });
    } catch (const std::system_error&) { recon_message_ = "USB discovery unavailable"; }
    recon_generation_.set(recon_generation_.value() + 1);
}
void BaseViewModel::recon_move(int direction) {
    if (recon_job_.valid() || !direction) return;
    std::size_t count = 0;
    switch (recon_view_) {
        case ReconView::Sessions: count = recon_files_.size(); break;
        case ReconView::Categories: count = 4; break;
        case ReconView::Items:
            count = recon_category_ == 0 ? recon_session_.access_points.size() :
                    recon_category_ == 1 ? recon_session_.stations.size() :
                    recon_category_ == 2 ? recon_session_.probes.size() :
                                           recon_session_.bluetooth.size(); break;
        case ReconView::Information: return;
        case ReconView::Drives: count = recon_usb_devices_.size(); break;
        case ReconView::UsbFiles: count = recon_usb_files_.size(); break;
    }
    if (count) recon_cursor_ = (recon_cursor_ + count + (direction < 0 ? count - 1 : 1)) % count;
    recon_generation_.set(recon_generation_.value() + 1);
}
void BaseViewModel::recon_activate() {
    if (recon_job_.valid()) return;
    if (recon_view_ == ReconView::Sessions && recon_cursor_ < recon_files_.size()) {
        std::string error;
        if (!platform::recon::load(recon_files_[recon_cursor_].name, recon_session_, error))
            recon_message_ = error;
        else { recon_view_ = ReconView::Categories; recon_cursor_ = 0; recon_message_.clear(); }
    } else if (recon_view_ == ReconView::Categories) {
        recon_category_ = recon_cursor_;
        recon_cursor_ = 0;
        recon_view_ = ReconView::Items;
    } else if (recon_view_ == ReconView::Items) {
        const auto count = recon_category_ == 0 ? recon_session_.access_points.size() :
                           recon_category_ == 1 ? recon_session_.stations.size() :
                           recon_category_ == 2 ? recon_session_.probes.size() : recon_session_.bluetooth.size();
        if (recon_cursor_ >= count) return;
        recon_item_cursor_ = recon_cursor_;
        recon_view_ = ReconView::Information;
    } else if (recon_view_ == ReconView::Drives && recon_cursor_ < recon_usb_devices_.size()) {
        recon_usb_cursor_ = recon_cursor_;
        auto selected = recon_usb_devices_[recon_cursor_];
        recon_job_kind_ = ReconJobKind::Mount;
        recon_message_ = "Opening USB drive...";
        try {
            recon_job_ = std::async(std::launch::async, [selected] {
                ReconJobResult result;
                auto devices = platform::portal::usb_devices();
                auto found = std::find_if(devices.begin(), devices.end(), [&](const auto& item) {
                    return item.interface == selected.interface && item.device_id == selected.device_id &&
                           item.disk_sequence == selected.disk_sequence;
                });
                if (found == devices.end()) { result.message = "USB drive changed or removed"; return result; }
                auto device = *found;
                const auto mounted = platform::portal::mount_usb(device);
                result.ok = mounted.ok;
                result.message = mounted.message;
                if (result.ok) {
                    result.devices.push_back(device);
                    result.files = platform::recon::list_pcap(device.mount_path);
                    result.message = result.files.empty() ? "No .pcap files in USB root or Marauder/pcap" :
                                                          "Choose a PCAP to import";
                }
                return result;
            });
        } catch (const std::system_error&) { recon_message_ = "USB mount worker unavailable"; }
    } else if (recon_view_ == ReconView::UsbFiles && recon_cursor_ < recon_usb_files_.size() &&
               recon_usb_cursor_ < recon_usb_devices_.size()) {
        const auto selected = recon_usb_devices_[recon_usb_cursor_];
        const auto filename = recon_usb_files_[recon_cursor_].relative_path;
        const auto reserve = model_.reserve_mib();
        recon_progress_ = std::make_shared<platform::recon::ImportProgress>();
        auto progress = recon_progress_;
        recon_job_kind_ = ReconJobKind::Import;
        recon_message_ = "Copying and reading PCAP...";
        try {
            recon_job_ = std::async(std::launch::async, [selected, filename, reserve, progress] {
                ReconJobResult result;
                const auto mounts = platform::portal::usb_mounts();
                const auto found = std::find_if(mounts.begin(), mounts.end(), [&](const auto& item) {
                    return item.interface == selected.interface && item.mount_id == selected.mount_id &&
                           item.mount_path == selected.mount_path;
                });
                if (found == mounts.end()) { result.message = "USB drive changed or removed"; return result; }
                result.ok = platform::recon::import_pcap(found->mount_path, filename, reserve,
                                                         result.session, result.message, progress.get());
                if (result.ok) result.message = "Imported PCAP and built device lists";
                return result;
            });
        } catch (const std::system_error&) { recon_message_ = "PCAP import worker unavailable"; }
    }
    recon_generation_.set(recon_generation_.value() + 1);
}
void BaseViewModel::recon_back() {
    if (recon_job_.valid()) {
        if (recon_job_kind_ == ReconJobKind::Import) {
            recon_progress_->cancel = true;
            recon_message_ = "Canceling import...";
            recon_generation_.set(recon_generation_.value() + 1);
        }
        return;
    }
    if (recon_view_ == ReconView::Information) {
        recon_view_ = ReconView::Items; recon_cursor_ = recon_item_cursor_;
    } else if (recon_view_ == ReconView::Items) {
        recon_view_ = ReconView::Categories; recon_cursor_ = recon_category_;
    } else if (recon_view_ == ReconView::Categories || recon_view_ == ReconView::Drives) {
        recon_view_ = ReconView::Sessions; recon_cursor_ = 0;
    } else if (recon_view_ == ReconView::UsbFiles) {
        recon_view_ = ReconView::Drives; recon_cursor_ = recon_usb_cursor_;
    } else { show_dashboard_page(); return; }
    recon_generation_.set(recon_generation_.value() + 1);
}

void BaseViewModel::show_pcap_files_page() {
    stop_wifi_capture();
    pcap_view_ = PcapView::Categories;
    refresh_pcap_files();
    pcap_details_ = false;
    model_.set_current_page(model::AppPage::PcapFiles);
    publish_navigation();
}

void BaseViewModel::refresh_pcap_files() {
    const auto selected = selected_pcap_name();
    pcap_all_files_ = platform::pcap::list_files();
    pcap_files_.clear();
    for (const auto& file : pcap_all_files_)
        if (pcap_category_ == platform::pcap::Category::All || file.category == pcap_category_)
            pcap_files_.push_back(file);
    const auto found = std::find_if(pcap_files_.begin(), pcap_files_.end(),
                                    [&](const auto& file) { return file.name == selected; });
    if (found != pcap_files_.end()) pcap_cursor_ = static_cast<std::size_t>(found - pcap_files_.begin());
    else if (pcap_cursor_ >= pcap_files_.size()) pcap_cursor_ = pcap_files_.empty() ? 0 : pcap_files_.size() - 1;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::move_pcap_category(int direction) {
    if (pcap_view_ != PcapView::Categories || !direction) return;
    const int current = static_cast<int>(pcap_category_);
    const int next = direction > 0 ? (current == 5 ? 0 : current + 1) :
                                     (current == 0 ? 5 : current - 1);
    pcap_category_ = static_cast<platform::pcap::Category>(next);
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::open_pcap_category() {
    if (pcap_view_ != PcapView::Categories) return;
    pcap_view_ = PcapView::Files;
    pcap_cursor_ = 0;
    pcap_files_.clear();
    refresh_pcap_files();
}

void BaseViewModel::pcap_files_back() {
    if (pcap_view_ != PcapView::Files) return;
    pcap_details_ = false;
    pcap_view_ = PcapView::Categories;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

std::size_t BaseViewModel::pcap_category_count(platform::pcap::Category category) const {
    if (category == platform::pcap::Category::All) return pcap_all_files_.size();
    return static_cast<std::size_t>(std::count_if(pcap_all_files_.begin(), pcap_all_files_.end(),
        [category](const auto& file) { return file.category == category; }));
}

std::size_t BaseViewModel::pcap_complete_handshake_count() const {
    return static_cast<std::size_t>(std::count_if(pcap_all_files_.begin(), pcap_all_files_.end(),
        [](const auto& file) { return file.category == platform::pcap::Category::Handshake &&
                                    file.handshake == platform::pcap::HandshakeStatus::Complete; }));
}

void BaseViewModel::move_pcap_file(int direction) {
    if (pcap_view_ != PcapView::Files || pcap_files_.empty() || pcap_details_) return;
    if (direction < 0 && pcap_cursor_) --pcap_cursor_;
    if (direction > 0 && pcap_cursor_ + 1 < pcap_files_.size()) ++pcap_cursor_;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::toggle_pcap_details() {
    if (pcap_view_ != PcapView::Files || pcap_files_.empty()) return;
    pcap_details_ = !pcap_details_;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

std::string BaseViewModel::selected_pcap_name() const {
    return pcap_cursor_ < pcap_files_.size() ? pcap_files_[pcap_cursor_].name : "";
}

std::string BaseViewModel::delete_selected_pcap() {
    const auto name = selected_pcap_name();
    if (name.empty()) return "No capture selected";
    const auto path = platform::pcap::directory() / name;
    if (pcap_capture_.active() && pcap_capture_.path() == path.string()) return "Stop recording first";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || std::filesystem::is_symlink(path, ec) ||
        !std::filesystem::remove(path, ec) || ec) return "Could not delete capture";
    pcap_details_ = false;
    pcap_message_ = "Capture deleted";
    refresh_pcap_files();
    return pcap_message_;
}

void BaseViewModel::pcap_show_export_devices(bool all) {
    pcap_export_files_.clear();
    if (all) pcap_export_files_ = pcap_all_files_;
    else if (pcap_view_ == PcapView::Files && pcap_cursor_ < pcap_files_.size())
        pcap_export_files_.push_back(pcap_files_[pcap_cursor_]);
    if (pcap_export_files_.empty()) { pcap_message_ = "No captures to export"; return; }
    pcap_export_all_ = all;
    pcap_export_conflict_ = platform::portal::PcapConflict::Skip;
    pcap_export_return_view_ = pcap_view_;
    pcap_view_ = PcapView::Devices;
    pcap_details_ = false;
    pcap_device_cursor_ = 0;
    pcap_export_result_visible_ = pcap_capture_.active();
    pcap_message_ = pcap_capture_.active() ? "Stop recording before exporting" : "Refreshing USB storage...";
    refresh_pcap_devices(!pcap_export_result_visible_);
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::pcap_cycle_export_conflict() {
    if (pcap_view_ != PcapView::Devices || pcap_storage_busy()) return;
    using Policy = platform::portal::PcapConflict;
    pcap_export_conflict_ = pcap_export_conflict_ == Policy::Skip ? Policy::Rename :
                            pcap_export_conflict_ == Policy::Rename ? Policy::Replace : Policy::Skip;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

std::uint64_t BaseViewModel::pcap_export_total_bytes() const {
    std::uint64_t total = 0;
    for (const auto& file : pcap_export_files_) total += file.bytes;
    return total;
}

std::string BaseViewModel::pcap_export_current_name() const {
    const auto index = pcap_export_completed();
    return index < pcap_export_files_.size() ? pcap_export_files_[index].name : "";
}

void BaseViewModel::refresh_pcap_devices(bool clear_message) {
    if (pcap_devices_job_.valid() || pcap_mount_job_.valid() || pcap_export_job_.valid()) return;
    if (clear_message) {
        pcap_export_result_visible_ = false;
        pcap_message_ = "Refreshing USB storage...";
    }
    pcap_devices_job_ = std::async(std::launch::async, [] { return platform::portal::usb_devices(); });
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::move_pcap_device(int direction) {
    if (pcap_view_ != PcapView::Devices || pcap_devices_job_.valid() ||
        pcap_mount_job_.valid() || pcap_export_job_.valid()) return;
    if (direction < 0 && pcap_device_cursor_) --pcap_device_cursor_;
    if (direction > 0 && pcap_device_cursor_ + 1 < pcap_devices_.size()) ++pcap_device_cursor_;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::pcap_export_activate() {
    if (pcap_view_ != PcapView::Devices || pcap_devices_job_.valid() ||
        pcap_mount_job_.valid() || pcap_export_job_.valid()) return;
    if (pcap_capture_.active()) { pcap_message_ = "Stop recording before exporting"; pcap_export_result_visible_ = true; return; }
    if (pcap_device_cursor_ >= pcap_devices_.size()) { pcap_message_ = "No USB storage selected"; pcap_export_result_visible_ = true; return; }
    auto device = pcap_devices_[pcap_device_cursor_];
    if (device.mount_path.empty()) {
        pcap_message_ = "Mounting USB storage...";
        pcap_mount_job_ = std::async(std::launch::async, [device]() mutable {
            auto result = platform::portal::mount_usb(device);
            return std::make_pair(std::move(result), std::move(device));
        });
    } else if (device.read_only) {
        pcap_message_ = "USB storage is read-only";
        pcap_export_result_visible_ = true;
    } else {
        pcap_export_result_visible_ = false;
        pcap_export_cancel_->store(false);
        pcap_message_ = "Exporting to USB Marauder/pcap...";
        const auto files = pcap_export_files_;
        const auto cancel = pcap_export_cancel_;
        const auto conflict = pcap_export_conflict_;
        pcap_export_progress_.completed.store(0);
        pcap_export_progress_.skipped.store(0);
        pcap_export_progress_.bytes.store(0);
        pcap_export_progress_.inflight_bytes.store(0);
        pcap_export_job_ = std::async(std::launch::async, [this, device, files, cancel, conflict] {
            std::size_t exported = 0;
            for (const auto& file : files) {
                if (cancel->load()) return platform::portal::Result{false, "Export cancelled"};
                pcap_export_progress_.inflight_bytes.store(0);
                const auto result = platform::portal::export_pcap_isolated(
                    device, platform::pcap::directory(), file.name, false, {}, cancel.get(), 120,
                    conflict, &pcap_export_progress_.inflight_bytes);
                pcap_export_progress_.inflight_bytes.store(0);
                if (!result.ok) return platform::portal::Result{false,
                    std::to_string(exported) + " exported, " + std::to_string(pcap_export_progress_.skipped.load()) +
                    " skipped; " + result.message};
                if (result.message.rfind("Skipped", 0) == 0) ++pcap_export_progress_.skipped;
                else { ++exported; pcap_export_progress_.bytes.fetch_add(file.bytes); }
                ++pcap_export_progress_.completed;
            }
            return platform::portal::Result{true,
                std::to_string(exported) + " exported, " +
                std::to_string(pcap_export_progress_.skipped.load()) + " skipped to USB"};
        });
    }
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::pcap_export_back() {
    if (pcap_export_job_.valid()) { pcap_cancel_export(); return; }
    if (pcap_mount_job_.valid() || pcap_devices_job_.valid()) return;
    pcap_view_ = pcap_export_return_view_;
    pcap_message_.clear();
    pcap_export_result_visible_ = false;
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::pcap_cancel_export() {
    if (!pcap_export_job_.valid()) return;
    pcap_export_cancel_->store(true);
    pcap_message_ = "Cancelling export...";
    pcap_files_generation_.set(pcap_files_generation_.value() + 1);
}

void BaseViewModel::show_portal_files_page() {
    stop_wifi_capture();
    portal_view_ = PortalView::Local;
    portal_cursor_ = 0;
    portal_details_ = false;
    portal_summary_ = false;
    portal_message_.clear();
    refresh_portal_storage();
    model_.set_current_page(model::AppPage::PortalFiles);
    publish_navigation();
}

void BaseViewModel::refresh_portal_storage() {
    portal_local_files_ = platform::portal::list_local_html();
    std::string selected_device, selected_device_id, selected_disk_sequence, selected_mount_id;
    if (!portal_mounts_.empty() && portal_cursor_ < portal_mounts_.size() &&
        portal_view_ == PortalView::Devices)
        selected_device = portal_mounts_[portal_cursor_].interface;
    if (portal_view_ == PortalView::External && portal_mount_cursor_ < portal_mounts_.size()) {
        selected_device = portal_mounts_[portal_mount_cursor_].interface;
        selected_device_id = portal_mounts_[portal_mount_cursor_].device_id;
        selected_disk_sequence = portal_mounts_[portal_mount_cursor_].disk_sequence;
        selected_mount_id = portal_mounts_[portal_mount_cursor_].mount_id;
    }
    const auto mounts = platform::portal::usb_devices();
    portal_mounts_ = mounts;
    if (portal_view_ == PortalView::Devices) {
        const auto found = std::find_if(portal_mounts_.begin(), portal_mounts_.end(), [&](const auto& item) {
            return item.interface == selected_device;
        });
        portal_cursor_ = found == portal_mounts_.end() ?
            std::min(portal_cursor_, portal_mounts_.empty() ? std::size_t{0} : portal_mounts_.size() - 1) :
            static_cast<std::size_t>(std::distance(portal_mounts_.begin(), found));
        if (portal_mounts_.empty()) portal_message_ = "Insert a mounted USB thumb drive";
        else if (portal_message_ == "Insert a mounted USB thumb drive" || portal_message_ == "USB drive removed")
            portal_message_ = "Select an external storage device";
    } else if (portal_view_ == PortalView::External) {
        const auto found = std::find_if(portal_mounts_.begin(), portal_mounts_.end(), [&](const auto& item) {
            return item.interface == selected_device && item.device_id == selected_device_id &&
                   item.disk_sequence == selected_disk_sequence && item.mount_id == selected_mount_id;
        });
        if (found == portal_mounts_.end() || found->mount_path.empty()) {
            portal_view_ = PortalView::Devices;
            portal_cursor_ = 0;
            portal_mount_cursor_ = 0;
            portal_external_files_.clear();
            portal_selected_.clear();
            portal_message_ = "USB drive removed";
        } else {
            portal_mount_cursor_ = static_cast<std::size_t>(std::distance(portal_mounts_.begin(), found));
        }
    } else {
        portal_cursor_ = std::min(portal_cursor_, portal_local_files_.empty() ? std::size_t{0} : portal_local_files_.size() - 1);
    }
    portal_refresh_tick_ = lv_tick_get();
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

void BaseViewModel::portal_move(int direction) {
    if (portal_import_job_.valid() || portal_mount_job_.valid() || portal_list_job_.valid() || portal_details_) return;
    portal_summary_ = false;
    const std::size_t count = portal_view_ == PortalView::Local ? portal_local_files_.size() :
        portal_view_ == PortalView::Devices ? portal_mounts_.size() : portal_external_files_.size();
    if (direction < 0 && portal_cursor_) --portal_cursor_;
    if (direction > 0 && portal_cursor_ + 1 < count) ++portal_cursor_;
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

void BaseViewModel::start_portal_listing() {
    if (portal_list_job_.valid() || portal_mount_cursor_ >= portal_mounts_.size()) return;
    const auto mount = portal_mounts_[portal_mount_cursor_];
    portal_message_ = "Reading USB root";
    try {
        portal_list_job_ = std::async(std::launch::async, [mount] {
            return platform::portal::list_mount_html_isolated(mount);
        });
    } catch (const std::system_error&) { portal_message_ = "Listing worker unavailable"; portal_summary_ = true; }
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

void BaseViewModel::portal_activate() {
    if (portal_import_job_.valid() || portal_mount_job_.valid() || portal_list_job_.valid()) return;
    portal_summary_ = false;
    if (portal_view_ == PortalView::Local) {
        if (!portal_local_files_.empty() && portal_cursor_ < portal_local_files_.size()) portal_details_ = true;
    } else if (portal_view_ == PortalView::Devices) {
        if (portal_cursor_ < portal_mounts_.size()) {
            portal_mount_cursor_ = portal_cursor_;
            if (portal_mounts_[portal_mount_cursor_].mount_path.empty()) {
                auto device = portal_mounts_[portal_mount_cursor_];
                portal_message_ = "Mounting USB storage";
                try {
                    portal_mount_job_ = std::async(std::launch::async, [device = std::move(device)]() mutable {
                        const auto result = platform::portal::mount_usb(device);
                        return std::make_pair(result, std::move(device));
                    });
                } catch (const std::system_error&) { portal_message_ = "Mount worker unavailable"; portal_summary_ = true; }
                portal_files_generation_.set(portal_files_generation_.value() + 1);
                return;
            }
            portal_view_ = PortalView::External;
            portal_cursor_ = 0;
            start_portal_listing();
        }
    } else if (portal_cursor_ < portal_selected_.size()) {
        portal_selected_[portal_cursor_] = !portal_selected_[portal_cursor_];
        const auto marked = static_cast<std::size_t>(std::count(portal_selected_.begin(), portal_selected_.end(), true));
        portal_message_ = std::to_string(marked) + " marked";
    }
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

void BaseViewModel::portal_back() {
    if (portal_mount_job_.valid() || portal_list_job_.valid()) return;
    portal_summary_ = false;
    if (portal_details_) portal_details_ = false;
    else if (portal_view_ == PortalView::External) { portal_view_ = PortalView::Devices; portal_cursor_ = portal_mount_cursor_; }
    else if (portal_view_ == PortalView::Devices) { portal_view_ = PortalView::Local; portal_cursor_ = 0; }
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

void BaseViewModel::portal_show_external() {
    if (portal_import_job_.valid() || portal_mount_job_.valid() || portal_list_job_.valid()) return;
    portal_summary_ = false;
    portal_details_ = false;
    portal_view_ = PortalView::Devices;
    portal_cursor_ = 0;
    portal_message_.clear();
    refresh_portal_storage();
}

void BaseViewModel::portal_import(bool all) {
    if (portal_import_job_.valid() || portal_list_job_.valid() || portal_view_ != PortalView::External ||
        portal_mount_cursor_ >= portal_mounts_.size()) return;
    std::vector<std::string> names;
    for (std::size_t i = 0; i < portal_external_files_.size(); ++i)
        if (all || (i < portal_selected_.size() && portal_selected_[i])) names.push_back(portal_external_files_[i].name);
    if (names.empty()) {
        portal_message_ = "Mark files with Enter or press A for all";
        portal_summary_ = true;
        portal_files_generation_.set(portal_files_generation_.value() + 1);
        return;
    }
    const auto mount = portal_mounts_[portal_mount_cursor_];
    const auto reserve = static_cast<std::uint64_t>(model_.reserve_mib()) * 1024ULL * 1024ULL;
    portal_import_cancel_ = false;
    portal_summary_ = false;
    portal_import_done_ = 0;
    portal_import_total_ = names.size();
    portal_message_ = "Importing portal HTML";
    try {
        portal_import_job_ = std::async(std::launch::async, [this, mount, names = std::move(names), reserve] {
            std::size_t imported = 0, failed = 0;
            std::string error;
            bool cancelled = false;
            for (const auto& name : names) {
                if (portal_import_cancel_.load()) { cancelled = true; break; }
                const auto result = platform::portal::import_html_isolated(mount, name, reserve,
                                                                           &portal_import_cancel_);
                if (!result.ok && result.message == "Import cancelled") { cancelled = true; break; }
                if (result.ok) ++imported;
                else { ++failed; error = result.message; }
                portal_import_done_.fetch_add(1);
            }
            if (cancelled) return std::to_string(imported) + " imported; cancelled";
            if (!failed) return std::to_string(imported) + (imported == 1 ? " portal imported" : " portals imported");
            return std::to_string(imported) + " imported, " + std::to_string(failed) + " failed" +
                   (error.empty() ? "" : ": " + error);
        });
    } catch (const std::system_error&) {
        portal_import_total_ = 0;
        portal_message_ = "Import worker unavailable";
    }
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

void BaseViewModel::portal_cancel_import() {
    if (!portal_import_job_.valid()) return;
    portal_import_cancel_ = true;
    portal_message_ = "Cancelling import";
    portal_files_generation_.set(portal_files_generation_.value() + 1);
}

std::string BaseViewModel::selected_portal_name() const {
    return portal_view_ == PortalView::Local && portal_cursor_ < portal_local_files_.size() ?
        portal_local_files_[portal_cursor_].name : std::string{};
}

bool BaseViewModel::prepare_evil_portal_radio(const platform::wireless::AdapterInfo& adapter) {
    if (wifi_scan_running_) stop_wifi_capture();
    if (!active_monitor_ids_.count(adapter.stable_id)) return true;
    evil_portal_restore_monitor_id_ = adapter.stable_id;
    evil_portal_restore_monitor_name_ = adapter.interface_name;
    evil_portal_restore_monitor_identity_ = monitor_identity(adapter, false);
    const auto result = monitor_session_for(adapter.stable_id).stop();
    active_monitor_ids_.erase(adapter.stable_id);
    if (monitor_owner_ == adapter.stable_id) monitor_owner_.clear();
    if (result == "Monitor off") return true;
    evil_portal_message_ = result.empty() ? "Could not release monitor mode" : result;
    const auto restore = restore_evil_portal_monitor();
    if (!restore.empty()) evil_portal_message_ += "; " + restore;
    return false;
}

std::string BaseViewModel::restore_evil_portal_monitor() {
    if (evil_portal_restore_monitor_id_.empty()) return {};
    const auto id = std::exchange(evil_portal_restore_monitor_id_, {});
    (void)std::exchange(evil_portal_restore_monitor_name_, {});
    auto identity = std::exchange(evil_portal_restore_monitor_identity_, {});
    const auto result = monitor_session_for(id).start(std::move(identity));
    if (result == "Monitor on") {
        active_monitor_ids_.insert(id);
        if (model_.selected_adapter_id() == id) monitor_owner_ = id;
        return {};
    }
    return result.empty() ? "Could not restore monitor mode" : result;
}

std::string BaseViewModel::stop_evil_portal_and_restore_monitor() {
    evil_portal_session_.stop();
    auto status = evil_portal_session_.status();
    const auto restore = restore_evil_portal_monitor();
    if (!restore.empty()) status += "; " + restore;
    return status;
}

std::string BaseViewModel::delete_portal(const std::string& name) {
    if (portal_import_job_.valid() || name.empty()) return "No portal selected";
    const auto result = platform::portal::delete_local_html(name);
    portal_message_ = result.message;
    portal_details_ = false;
    refresh_portal_storage();
    return portal_message_;
}

void BaseViewModel::show_evil_portal_page(std::size_t target) {
    if (evil_portal_session_.active()) stop_evil_portal_and_restore_monitor();
    const auto selected = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
        return adapter.stable_id == model_.selected_adapter_id();
    });
    evil_portal_networks_ = wifi_networks_;
    evil_portal_html_ = platform::portal::list_local_html();
    evil_portal_channels_.clear();
    if (selected != adapters_.end()) {
        for (const auto mhz : selected->frequencies) {
            const int channel = platform::wireless::channel_number(mhz);
            if (platform::evil_portal::supported_channel(channel)) evil_portal_channels_.push_back(channel);
        }
        std::sort(evil_portal_channels_.begin(), evil_portal_channels_.end());
        evil_portal_channels_.erase(std::unique(evil_portal_channels_.begin(), evil_portal_channels_.end()),
                                    evil_portal_channels_.end());
    }
    if (evil_portal_channels_.empty()) evil_portal_channels_ = {1, 6, 11};
    evil_portal_events_.clear();
    evil_portal_capture_count_ = 0;
    evil_portal_connected_clients_ = 0;
    evil_portal_detail_page_ = 0;
    evil_portal_live_follow_ = true;
    evil_portal_password_.clear();
    evil_portal_html_path_.clear();
    evil_portal_editing_ = false;
    evil_portal_cursor_ = 0;
    evil_portal_message_.clear();
    evil_portal_from_ap_ = target < evil_portal_networks_.size();
    evil_portal_karma_ = false;
    evil_portal_from_probe_ = false;
    evil_portal_runtime_started_ = false;
    evil_portal_started_tick_ = 0;
    karma_sources_.clear();
    karma_plan_ = {};
    if (evil_portal_from_ap_) {
        const auto& ap = evil_portal_networks_[target];
        evil_portal_ssid_ = ap.raw_ssid;
        evil_portal_channel_ = ap.channel;
        if (evil_portal_ssid_.empty()) {
            evil_portal_view_ = EvilPortalView::Ssid;
            evil_portal_editing_ = true;
            evil_portal_message_ = "Hidden AP: enter the SSID to clone";
        } else {
            evil_portal_view_ = EvilPortalView::Security;
            evil_portal_message_ = "Cloning raw collected SSID and channel";
        }
    } else {
        evil_portal_ssid_.clear();
        evil_portal_channel_ = evil_portal_channels_.front();
        evil_portal_view_ = EvilPortalView::Source;
        evil_portal_message_ = "Choose a collected AP or Custom SSID";
    }
    model_.set_current_page(model::AppPage::EvilPortal);
    publish_navigation();
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

void BaseViewModel::show_karma_page() {
    show_evil_portal_page();
    evil_portal_karma_ = true;
    evil_portal_from_probe_ = false;
    karma_sources_.clear();
    for (const auto& request : probe_requests_)
        if (!request.wildcard && !request.raw_ssid.empty() && request.raw_ssid.size() <= 32)
            karma_sources_.push_back(request);
    evil_portal_view_ = EvilPortalView::Source;
    evil_portal_cursor_ = 0;
    evil_portal_message_ = karma_sources_.empty() ?
        "Collect named probe requests, then refresh this stable snapshot" :
        "Select exactly one retained named probe-request SSID";
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

void BaseViewModel::show_karma_probe_target(std::size_t target) {
    if (target >= probe_requests_.size()) return;
    const auto selected = probe_requests_[target];
    show_karma_page();
    evil_portal_from_probe_ = true;
    platform::wireless::KarmaEvidence evidence{selected.raw_ssid, selected.ssid,
        selected.last_station, selected.requests, selected.frequency_mhz, selected.wildcard};
    karma_plan_ = platform::wireless::build_karma_plan(evidence, evil_portal_channels_);
    if (!karma_plan_.error.empty()) {
        evil_portal_message_ = karma_plan_.error;
        evil_portal_view_ = EvilPortalView::Source;
    } else {
        evil_portal_ssid_ = karma_plan_.evidence.raw_ssid;
        evil_portal_password_.clear();
        evil_portal_channel_ = karma_plan_.channel;
        evil_portal_view_ = EvilPortalView::Channel;
        const auto channel = std::find(evil_portal_channels_.begin(), evil_portal_channels_.end(),
                                       evil_portal_channel_);
        evil_portal_cursor_ = channel == evil_portal_channels_.end() ? 0 :
            static_cast<std::size_t>(std::distance(evil_portal_channels_.begin(), channel));
        evil_portal_message_ = "Karma forces Open security; choose the AP channel";
    }
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

unsigned BaseViewModel::evil_portal_seconds_remaining() const {
    if (!evil_portal_karma_) return 0;
    if (!evil_portal_runtime_started_) return 300;
    const auto elapsed = lv_tick_elaps(evil_portal_started_tick_) / 1000U;
    return elapsed >= 300U ? 0U : 300U - elapsed;
}

void BaseViewModel::evil_portal_move(int direction) {
    if (evil_portal_editing_ || direction == 0) return;
    if (evil_portal_view_ == EvilPortalView::Live) {
        if (evil_portal_events_.empty()) return;
        const auto count = evil_portal_events_.size();
        evil_portal_cursor_ = direction < 0 ? (evil_portal_cursor_ + count - 1) % count :
                                               (evil_portal_cursor_ + 1) % count;
        evil_portal_live_follow_ = evil_portal_cursor_ + 1 == count;
        evil_portal_generation_.set(evil_portal_generation_.value() + 1);
        return;
    }
    if (evil_portal_view_ == EvilPortalView::LiveDetail) {
        if (evil_portal_cursor_ >= evil_portal_events_.size()) return;
        const auto detail = evil_portal_submission_detail();
        const auto pages = std::max<std::size_t>(1, (detail.size() + kPortalDetailPageBytes - 1) /
                                                    kPortalDetailPageBytes);
        evil_portal_detail_page_ = direction < 0 ?
            (evil_portal_detail_page_ + pages - 1) % pages : (evil_portal_detail_page_ + 1) % pages;
        evil_portal_generation_.set(evil_portal_generation_.value() + 1);
        return;
    }
    std::size_t count = 0;
    switch (evil_portal_view_) {
        case EvilPortalView::Source: count = evil_portal_karma_ ? karma_sources_.size() + 1 :
                                                          evil_portal_networks_.size() + 1; break;
        case EvilPortalView::Security: count = 2; break;
        case EvilPortalView::Channel: count = evil_portal_channels_.size(); break;
        case EvilPortalView::Html: count = evil_portal_html_.size(); break;
        case EvilPortalView::Live:
        case EvilPortalView::LiveDetail: break;
        default: break;
    }
    if (count) evil_portal_cursor_ = direction < 0 ? (evil_portal_cursor_ + count - 1) % count :
                                                       (evil_portal_cursor_ + 1) % count;
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

void BaseViewModel::evil_portal_key(uint32_t key) {
    if (!evil_portal_editing_) return;
    auto& value = evil_portal_view_ == EvilPortalView::Ssid ? evil_portal_ssid_ : evil_portal_password_;
    const std::size_t maximum = evil_portal_view_ == EvilPortalView::Ssid ? 32 : 63;
    if (key == LV_KEY_ESC) {
        evil_portal_editing_ = false;
        evil_portal_message_ = "Entry cancelled";
    } else if (key == LV_KEY_ENTER) {
        const bool valid = evil_portal_view_ == EvilPortalView::Ssid ? !value.empty() : value.size() >= 8;
        if (!valid) evil_portal_message_ = evil_portal_view_ == EvilPortalView::Ssid ?
            "SSID must contain 1 to 32 bytes" : "Password must contain 8 to 63 bytes";
        else {
            evil_portal_editing_ = false;
            evil_portal_view_ = evil_portal_view_ == EvilPortalView::Ssid ?
                EvilPortalView::Security : EvilPortalView::Channel;
            evil_portal_cursor_ = 0;
            if (evil_portal_view_ == EvilPortalView::Channel) {
                const auto channel = std::find(evil_portal_channels_.begin(), evil_portal_channels_.end(), evil_portal_channel_);
                if (channel != evil_portal_channels_.end())
                    evil_portal_cursor_ = static_cast<std::size_t>(std::distance(evil_portal_channels_.begin(), channel));
            }
            evil_portal_message_.clear();
        }
    } else if (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL) {
        if (!value.empty()) value.pop_back();
    } else if (key >= 32 && key <= 126 && value.size() < maximum) {
        value.push_back(static_cast<char>(key));
    }
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

void BaseViewModel::evil_portal_activate() {
    if (evil_portal_editing_) return;
    switch (evil_portal_view_) {
        case EvilPortalView::Source:
            if (evil_portal_karma_) {
                if (evil_portal_cursor_ == 0) {
                    show_probe_requests_page(true);
                    return;
                }
                if (evil_portal_cursor_ - 1 < karma_sources_.size()) {
                    const auto& selected = karma_sources_[evil_portal_cursor_ - 1];
                    platform::wireless::KarmaEvidence evidence{selected.raw_ssid, selected.ssid,
                        selected.last_station, selected.requests, selected.frequency_mhz, selected.wildcard};
                    karma_plan_ = platform::wireless::build_karma_plan(evidence, evil_portal_channels_);
                    if (!karma_plan_.error.empty()) { evil_portal_message_ = karma_plan_.error; break; }
                    evil_portal_ssid_ = karma_plan_.evidence.raw_ssid;
                    evil_portal_password_.clear();
                    evil_portal_channel_ = karma_plan_.channel;
                    evil_portal_view_ = EvilPortalView::Channel;
                    const auto channel = std::find(evil_portal_channels_.begin(), evil_portal_channels_.end(),
                                                   evil_portal_channel_);
                    evil_portal_cursor_ = channel == evil_portal_channels_.end() ? 0 :
                        static_cast<std::size_t>(std::distance(evil_portal_channels_.begin(), channel));
                    evil_portal_message_ = "Karma forces Open security; choose the AP channel";
                }
            } else if (evil_portal_cursor_ == 0) {
                evil_portal_ssid_.clear(); evil_portal_view_ = EvilPortalView::Ssid;
                evil_portal_editing_ = true; evil_portal_message_ = "Type custom SSID; Enter accepts";
            } else if (evil_portal_cursor_ - 1 < evil_portal_networks_.size()) {
                const auto& ap = evil_portal_networks_[evil_portal_cursor_ - 1];
                evil_portal_ssid_ = ap.raw_ssid;
                evil_portal_channel_ = ap.channel;
                if (evil_portal_ssid_.empty()) {
                    evil_portal_view_ = EvilPortalView::Ssid; evil_portal_editing_ = true;
                    evil_portal_message_ = "Hidden AP: type the raw SSID";
                } else {
                    evil_portal_view_ = EvilPortalView::Security; evil_portal_cursor_ = 0;
                    evil_portal_message_ = "Using collected raw SSID and channel";
                }
            }
            break;
        case EvilPortalView::Ssid:
            evil_portal_editing_ = true; evil_portal_message_ = "Type SSID; Enter accepts"; break;
        case EvilPortalView::Security:
            if (evil_portal_cursor_ == 0) {
                evil_portal_password_.clear(); evil_portal_view_ = EvilPortalView::Channel;
                const auto channel = std::find(evil_portal_channels_.begin(), evil_portal_channels_.end(), evil_portal_channel_);
                evil_portal_cursor_ = channel == evil_portal_channels_.end() ? 0 :
                    static_cast<std::size_t>(std::distance(evil_portal_channels_.begin(), channel));
                evil_portal_message_.clear();
            } else {
                evil_portal_password_.clear(); evil_portal_editing_ = true;
                evil_portal_message_ = "Type WPA2 password; Enter accepts";
            }
            break;
        case EvilPortalView::Channel:
            if (!evil_portal_channels_.empty()) evil_portal_channel_ = evil_portal_channels_[evil_portal_cursor_];
            evil_portal_view_ = EvilPortalView::Html; evil_portal_cursor_ = 0;
            evil_portal_message_ = evil_portal_html_.empty() ? "Import HTML under Files & Storage first" : "Select portal HTML";
            break;
        case EvilPortalView::Html:
            if (evil_portal_cursor_ < evil_portal_html_.size()) {
                evil_portal_html_path_ = platform::portal::local_directory() / evil_portal_html_[evil_portal_cursor_].name;
                evil_portal_view_ = EvilPortalView::Review; evil_portal_cursor_ = 0;
                evil_portal_message_ = "Review carefully; Enter explicitly starts";
            }
            break;
        case EvilPortalView::Review: {
            const auto warning = collection_warning(model::RadioRequirement::Selected);
            if (!warning.empty()) { evil_portal_message_ = warning; break; }
            const auto selected = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
                return adapter.stable_id == model_.selected_adapter_id();
            });
            if (selected == adapters_.end()) { evil_portal_message_ = "Selected WiFi adapter is unavailable"; break; }
            if (!prepare_evil_portal_radio(*selected)) break;
            unsigned ifindex{};
            try {
                std::size_t used{}; ifindex = static_cast<unsigned>(std::stoul(selected->ifindex, &used));
                if (used != selected->ifindex.size()) ifindex = 0;
            } catch (...) { ifindex = 0; }
            if (!ifindex) {
                evil_portal_message_ = "WiFi adapter identity changed";
                const auto restore = restore_evil_portal_monitor();
                if (!restore.empty()) evil_portal_message_ += "; " + restore;
                break;
            }
            platform::evil_portal::Config config{selected->interface_name, ifindex, evil_portal_ssid_,
                evil_portal_password_, evil_portal_channel_, evil_portal_html_path_};
            config.max_runtime_seconds = evil_portal_karma_ ? 300U : 0U;
            std::string error;
            if (evil_portal_session_.start(config, error)) {
                evil_portal_started_tick_ = 0;
                evil_portal_runtime_started_ = false;
                evil_portal_last_remaining_ = 301;
                evil_portal_view_ = EvilPortalView::Live;
                evil_portal_events_.clear(); evil_portal_capture_count_ = 0;
                evil_portal_connected_clients_ = 0;
                evil_portal_cursor_ = 0; evil_portal_detail_page_ = 0;
                evil_portal_live_follow_ = true; evil_portal_message_ = "Starting portal";
            } else {
                evil_portal_message_ = error;
                const auto restore = restore_evil_portal_monitor();
                if (!restore.empty()) evil_portal_message_ += "; " + restore;
            }
            break;
        }
        case EvilPortalView::Live:
            if (!evil_portal_events_.empty()) {
                evil_portal_cursor_ = std::min(evil_portal_cursor_, evil_portal_events_.size() - 1);
                evil_portal_detail_page_ = 0;
                evil_portal_live_follow_ = false;
                evil_portal_view_ = EvilPortalView::LiveDetail;
            }
            break;
        case EvilPortalView::LiveDetail:            evil_portal_view_ = EvilPortalView::Live;
            break;
    }
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

void BaseViewModel::evil_portal_back() {
    if (evil_portal_editing_) {
        evil_portal_editing_ = false;
        evil_portal_generation_.set(evil_portal_generation_.value() + 1);
        return;
    }
    if (evil_portal_view_ == EvilPortalView::Live) {
        evil_portal_message_ = evil_portal_karma_ ?
            "Exiting Karma...\nStopping services and restoring WiFi" :
            "Exiting Evil Portal...\nStopping services and restoring WiFi";
        evil_portal_generation_.set(evil_portal_generation_.value() + 1);
        // Cleanup can take several seconds while the helper tears down services and
        // restores the adapter. Render the progress message before waiting for it.
        lv_refr_now(nullptr);
        evil_portal_message_ = stop_evil_portal_and_restore_monitor();
        evil_portal_view_ = EvilPortalView::Review;
        evil_portal_generation_.set(evil_portal_generation_.value() + 1); return;
    }
    if (evil_portal_view_ == EvilPortalView::LiveDetail) {
        evil_portal_view_ = EvilPortalView::Live;
        evil_portal_generation_.set(evil_portal_generation_.value() + 1);
        return;
    }
    switch (evil_portal_view_) {
        case EvilPortalView::Ssid: evil_portal_view_ = EvilPortalView::Source; break;
        case EvilPortalView::Security: evil_portal_view_ = EvilPortalView::Ssid; break;
        case EvilPortalView::Channel:
            if (evil_portal_karma_ && evil_portal_from_probe_) {
                probe_requests_from_karma_ = true;
                model_.set_current_page(model::AppPage::WifiScan);
                wifi_view_ = 21; wifi_scan_details_expanded_ = true;
                publish_navigation(); publish_wifi_scan();
                return;
            }
            evil_portal_view_ = evil_portal_karma_ ? EvilPortalView::Source : EvilPortalView::Security;
            break;
        case EvilPortalView::Html: evil_portal_view_ = EvilPortalView::Channel; break;
        case EvilPortalView::Review: evil_portal_view_ = EvilPortalView::Html; break;
        case EvilPortalView::Source:
            if (evil_portal_karma_) { show_dashboard_page(); return; }
            if (evil_portal_from_ap_ && wifi_scan_detail_index_ < wifi_networks_.size()) {
                stop_evil_portal_and_restore_monitor();
                wifi_view_ = 4; wifi_operation_index_ = static_cast<std::size_t>(ApOperation::EvilPortal); wifi_scan_details_expanded_ = true;
                model_.set_current_page(model::AppPage::WifiScan);
                publish_navigation(); publish_wifi_scan();
            } else show_dashboard_page();
            return;
        case EvilPortalView::Live: break;
        case EvilPortalView::LiveDetail: break;
    }
    evil_portal_cursor_ = 0;
    evil_portal_generation_.set(evil_portal_generation_.value() + 1);
}

std::string BaseViewModel::evil_portal_submission_detail() const {
    if (evil_portal_cursor_ >= evil_portal_events_.size()) return {};
    const auto& event = evil_portal_events_[evil_portal_cursor_];
    std::string text = "HTML " + screen_field(event.html_name) + "\nClient " +
        screen_identifier(event.client);
    for (const auto& field : event.fields)
        text += "\n" + screen_field(field.name) + " = " + screen_field(field.value);
    return text;
}

std::string BaseViewModel::portal_credentials_submission_detail() const {
    if (portal_credentials_cursor_ >= portal_credential_entries_.size()) return {};
    const auto& entry = portal_credential_entries_[portal_credentials_cursor_];
    std::string text = "HTML " + screen_field(entry.html_name) + "\nClient " +
        screen_identifier(entry.client) + "\nTime " + screen_field(entry.timestamp);
    for (const auto& field : entry.fields)
        text += "\n" + screen_field(field.name) + " = " + screen_field(field.value);
    return text;
}

void BaseViewModel::show_portal_credentials_page() {
    stop_evil_portal_and_restore_monitor();
    portal_credentials_view_ = PortalCredentialView::Files;
    portal_credentials_cursor_ = 0;
    portal_credentials_selected_name_.clear();
    model_.set_current_page(model::AppPage::PortalCredentials);
    publish_navigation();
    refresh_portal_credentials();
}

void BaseViewModel::refresh_portal_credentials() {
    if (portal_credentials_busy()) return;
    const auto result = platform::portal::list_credential_captures();
    portal_credential_files_ = result.files;
    portal_credentials_cursor_ = std::min(portal_credentials_cursor_, portal_credential_files_.empty() ?
        std::size_t{0} : portal_credential_files_.size() - 1);
    portal_credentials_message_ = result.ok && !result.files.empty() ? std::string{} : result.message;
    portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
}

void BaseViewModel::portal_credentials_move(int direction) {
    if (portal_credentials_busy() || direction == 0) return;
    if (portal_credentials_view_ == PortalCredentialView::Detail) {
        if (portal_credentials_cursor_ >= portal_credential_entries_.size()) return;
        const auto detail = portal_credentials_submission_detail();
        const auto pages = std::max<std::size_t>(1, (detail.size() + kPortalDetailPageBytes - 1) /
                                                    kPortalDetailPageBytes);
        portal_credentials_detail_page_ = direction < 0 ?
            (portal_credentials_detail_page_ + pages - 1) % pages :
            (portal_credentials_detail_page_ + 1) % pages;
        portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
        return;
    }
    const std::size_t count = portal_credentials_view_ == PortalCredentialView::Files ? portal_credential_files_.size() :
        portal_credentials_view_ == PortalCredentialView::Entries ? portal_credential_entries_.size() : portal_credential_mounts_.size();
    if (!count) return;
    portal_credentials_cursor_ = direction < 0 ? (portal_credentials_cursor_ + count - 1) % count :
                                                  (portal_credentials_cursor_ + 1) % count;
    portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
}

void BaseViewModel::portal_credentials_activate() {
    if (portal_credentials_busy()) return;
    if (portal_credentials_view_ == PortalCredentialView::Files) {
        const auto name = selected_portal_credentials_name();
        if (name.empty()) return;
        portal_credentials_cancel_->store(false);
        portal_credentials_message_ = "Loading credential capture...";
        try {
            auto cancel = portal_credentials_cancel_;
            portal_credentials_read_job_ = std::async(std::launch::async, [name, cancel] {
                return platform::portal::read_credential_capture(name, {}, cancel.get());
            });
        } catch (const std::system_error&) {
            portal_credentials_message_ = "Could not start credential capture reader";
        }
    } else if (portal_credentials_view_ == PortalCredentialView::Entries) {
        if (portal_credentials_cursor_ >= portal_credential_entries_.size()) return;
        portal_credentials_detail_page_ = 0;
        portal_credentials_view_ = PortalCredentialView::Detail;
    } else if (portal_credentials_view_ == PortalCredentialView::Detail) {
        portal_credentials_view_ = PortalCredentialView::Entries;
    } else if (portal_credentials_view_ == PortalCredentialView::Devices) {
        if (portal_credentials_cursor_ >= portal_credential_mounts_.size()) return;
        const auto mount = portal_credential_mounts_[portal_credentials_cursor_];
        const auto name = portal_credentials_selected_name_;
        portal_credentials_cancel_->store(false);
        portal_credentials_message_ = "Exporting credential capture...";
        try {
            auto cancel = portal_credentials_cancel_;
            portal_credentials_export_job_ = std::async(std::launch::async, [mount, name, cancel] {
                return platform::portal::export_credential_capture(mount, name, {}, cancel.get());
            });
        } catch (const std::system_error&) {
            portal_credentials_message_ = "Could not start credential export";
        }
    }
    portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
}

void BaseViewModel::portal_credentials_back() {
    if (portal_credentials_busy()) {
        portal_credentials_cancel_->store(true);
        portal_credentials_message_ = "Cancelling credential operation...";
        portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
        return;
    }
    if (portal_credentials_view_ == PortalCredentialView::Detail) {
        portal_credentials_view_ = PortalCredentialView::Entries;
        portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
    } else if (portal_credentials_view_ != PortalCredentialView::Files) {
        portal_credentials_view_ = PortalCredentialView::Files;
        portal_credentials_cursor_ = 0;
        portal_credentials_selected_name_.clear();
        portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
    } else show_dashboard_page();
}

void BaseViewModel::portal_credentials_show_export() {
    if (portal_credentials_busy()) return;
    const auto name = selected_portal_credentials_name();
    if (name.empty()) return;
    portal_credentials_selected_name_ = name;
    portal_credential_mounts_ = platform::portal::usb_mounts();
    portal_credentials_view_ = PortalCredentialView::Devices;
    portal_credentials_cursor_ = 0;
    portal_credentials_message_ = portal_credential_mounts_.empty() ? "Mount writable USB storage first" :
        "Choose mounted USB storage";
    portal_credentials_generation_.set(portal_credentials_generation_.value() + 1);
}

std::string BaseViewModel::selected_portal_credentials_name() const {
    if (portal_credentials_view_ != PortalCredentialView::Files ||
        portal_credentials_cursor_ >= portal_credential_files_.size()) return {};
    return portal_credential_files_[portal_credentials_cursor_].name;
}

std::string BaseViewModel::delete_selected_portal_credentials() {
    if (portal_credentials_busy()) return "Credential operation is still running";
    const auto name = selected_portal_credentials_name();
    if (name.empty()) return "No portal credential capture selected";
    const auto result = platform::portal::delete_credential_capture(name);
    refresh_portal_credentials();
    return result.message;
}

void BaseViewModel::show_credential_import_page() {
    stop_wifi_capture();
    credential_import_view_ = CredentialImportView::Instructions;
    credential_import_cursor_ = 0;
    credential_import_device_cursor_ = 0;
    credential_import_found_mask_ = 0;
    credential_import_pending_mask_ = 0;
    credential_import_marked_.fill(false);
    credential_import_message_ = "Put one value in each USB root file:";
    model_.set_current_page(model::AppPage::CredentialImport);
    publish_navigation();
    credential_import_generation_.set(credential_import_generation_.value() + 1);
}

void BaseViewModel::refresh_credential_devices() {
    if (credential_import_busy()) return;
    credential_import_view_ = CredentialImportView::Devices;
    credential_import_cursor_ = 0;
    credential_import_message_ = "Finding USB storage...";
    try {
        credential_devices_job_ = std::async(std::launch::async, [] {
            return platform::portal::usb_devices();
        });
    } catch (const std::system_error&) { credential_import_message_ = "USB discovery worker unavailable"; }
    credential_import_generation_.set(credential_import_generation_.value() + 1);
}

void BaseViewModel::credential_import_move(int direction) {
    if (credential_import_busy()) return;
    const auto count = credential_import_view_ == CredentialImportView::Instructions ? 0U :
        credential_import_view_ == CredentialImportView::Devices ?
        credential_import_devices_.size() : credential_import_fields_.size();
    if (direction < 0 && credential_import_cursor_) --credential_import_cursor_;
    if (direction > 0 && credential_import_cursor_ + 1 < count) ++credential_import_cursor_;
    credential_import_generation_.set(credential_import_generation_.value() + 1);
}

void BaseViewModel::start_credential_inspection() {
    if (credential_import_device_cursor_ >= credential_import_devices_.size()) return;
    const auto mount = credential_import_devices_[credential_import_device_cursor_];
    credential_import_message_ = "Checking credential filenames...";
    try {
        credential_inspect_job_ = std::async(std::launch::async, [mount] {
            return platform::portal::inspect_credentials_isolated(mount);
        });
    } catch (const std::system_error&) { credential_import_message_ = "Inspection worker unavailable"; }
    credential_import_generation_.set(credential_import_generation_.value() + 1);
}

void BaseViewModel::credential_import_activate() {
    if (credential_import_busy()) return;
    if (credential_import_view_ == CredentialImportView::Instructions) {
        refresh_credential_devices();
        return;
    }
    if (credential_import_view_ == CredentialImportView::Devices) {
        if (credential_import_cursor_ >= credential_import_devices_.size()) return;
        credential_import_device_cursor_ = credential_import_cursor_;
        auto device = credential_import_devices_[credential_import_device_cursor_];
        if (device.mount_path.empty()) {
            credential_import_message_ = "Mounting USB storage...";
            try {
                credential_mount_job_ = std::async(std::launch::async, [device = std::move(device)]() mutable {
                    const auto result = platform::portal::mount_usb(device);
                    return std::make_pair(result, std::move(device));
                });
            } catch (const std::system_error&) { credential_import_message_ = "Mount worker unavailable"; }
            credential_import_generation_.set(credential_import_generation_.value() + 1);
        } else start_credential_inspection();
        return;
    }
    if (credential_import_cursor_ < credential_import_marked_.size() &&
        credential_import_fields_[credential_import_cursor_].found) {
        credential_import_marked_[credential_import_cursor_] =
            !credential_import_marked_[credential_import_cursor_];
        credential_import_message_ = "Enter marks; I imports marked";
        credential_import_generation_.set(credential_import_generation_.value() + 1);
    }
}

void BaseViewModel::credential_import_back() {
    if (credential_import_busy()) return;
    if (credential_import_view_ == CredentialImportView::Fields) {
        credential_import_view_ = CredentialImportView::Devices;
        credential_import_cursor_ = credential_import_device_cursor_;
        credential_import_message_ = "Select USB storage";
        credential_import_generation_.set(credential_import_generation_.value() + 1);
    } else if (credential_import_view_ == CredentialImportView::Devices) {
        credential_import_view_ = CredentialImportView::Instructions;
        credential_import_cursor_ = 0;
        credential_import_message_ = "Put one value in each USB root file:";
        credential_import_generation_.set(credential_import_generation_.value() + 1);
    } else show_dashboard_page();
}

void BaseViewModel::credential_import_selected(bool all) {
    if (credential_import_busy() || credential_import_view_ != CredentialImportView::Fields ||
        credential_import_device_cursor_ >= credential_import_devices_.size()) return;
    constexpr std::uint32_t masks[] = {platform::portal::kCredentialWigleApiName,
                                       platform::portal::kCredentialWigleTokenKey,
                                       platform::portal::kCredentialWdgWarsApiKey};
    std::uint32_t selected{};
    for (std::size_t i = 0; i < credential_import_marked_.size(); ++i)
        if (credential_import_fields_[i].found && (all || credential_import_marked_[i])) selected |= masks[i];
    if (!selected) {
        credential_import_message_ = "Mark found credentials or press A";
        credential_import_generation_.set(credential_import_generation_.value() + 1);
        return;
    }
    credential_import_pending_mask_ = selected;
    const auto mount = credential_import_devices_[credential_import_device_cursor_];
    credential_import_message_ = "Importing selected credentials...";
    try {
        credential_import_job_ = std::async(std::launch::async, [mount, selected] {
            return platform::portal::import_credentials_isolated(mount, {}, selected);
        });
    } catch (const std::system_error&) { credential_import_message_ = "Import worker unavailable"; }
    credential_import_generation_.set(credential_import_generation_.value() + 1);
}

void BaseViewModel::show_wardrive_files_page() {
    stop_wifi_capture();
    refresh_wardrive_files();
    wardrive_details_ = false;
    model_.set_current_page(model::AppPage::WardriveFiles);
    publish_navigation();
}

void BaseViewModel::show_wardrive_stats_page() {
    stop_wifi_capture();
    model_.set_current_page(model::AppPage::WardriveStats);
    publish_navigation();
    refresh_wardrive_stats();
}

void BaseViewModel::refresh_wardrive_stats() {
    if (wardrive_stats_job_.valid()) {
        wardrive_stats_refresh_pending_ = true;
    } else {
        try {
            wardrive_stats_progress_->cancel = false;
            auto progress = wardrive_stats_progress_;
            wardrive_stats_job_ = std::async(std::launch::async, [progress] {
                auto wigle = std::async(std::launch::async, [progress] {
                    return platform::wardrive::fetch_account_stats("wigle", progress.get());
                });
                auto wdg = std::async(std::launch::async, [progress] {
                    return platform::wardrive::fetch_account_stats("wdg", progress.get());
                });
                return std::make_pair(wigle.get(), wdg.get());
            });
        } catch (const std::system_error&) {
            wigle_account_stats_ = {false, "Stats worker unavailable"};
            wdg_account_stats_ = wigle_account_stats_;
        }
    }
    wardrive_stats_generation_.set(wardrive_stats_generation_.value() + 1);
}

void BaseViewModel::cycle_wardrive_stats(int direction) {
    if (direction) {
        wardrive_stats_wdg_ = !wardrive_stats_wdg_;
        wardrive_stats_generation_.set(wardrive_stats_generation_.value() + 1);
    }
}

void BaseViewModel::refresh_wardrive_files() {
    wardrive_files_ = platform::wardrive::list_files();
    if (wardrive_cursor_ >= wardrive_files_.size())
        wardrive_cursor_ = wardrive_files_.empty() ? 0 : wardrive_files_.size() - 1;
    wardrive_files_generation_.set(wardrive_files_generation_.value() + 1);
}

void BaseViewModel::move_wardrive_file(int direction) {
    if (wardrive_details_ || wardrive_files_.empty()) return;
    if (direction < 0 && wardrive_cursor_) --wardrive_cursor_;
    if (direction > 0 && wardrive_cursor_ + 1 < wardrive_files_.size()) ++wardrive_cursor_;
    wardrive_files_generation_.set(wardrive_files_generation_.value() + 1);
}

void BaseViewModel::toggle_wardrive_details() {
    if (wardrive_files_.empty()) return;
    wardrive_details_ = !wardrive_details_;
    wardrive_files_generation_.set(wardrive_files_generation_.value() + 1);
}

std::string BaseViewModel::selected_wardrive_name() const {
    return wardrive_cursor_ < wardrive_files_.size() ? wardrive_files_[wardrive_cursor_].name : "";
}

std::string BaseViewModel::delete_selected_wardrive() {
    const auto name = selected_wardrive_name();
    if (name.empty()) return "No log selected";
    if (wardrive_upload_job_.valid()) return "Upload in progress";
    if (gps_log_.active() && gps_log_.path().filename() == name) return "Stop wardrive first";
    std::string error;
    if (!platform::wardrive::erase(name, error)) return error;
    wardrive_details_ = false;
    wardrive_message_ = "Wardrive log deleted";
    refresh_wardrive_files();
    return wardrive_message_;
}

std::string BaseViewModel::upload_selected_wardrive(const std::string& service) {
    const auto name = selected_wardrive_name();
    if (name.empty()) return "No log selected";
    if (!wardrive_files_[wardrive_cursor_].eligible) return "Log has no devices";
    if (service == "both") {
        std::vector<std::pair<std::string, std::string>> tasks;
        const auto& file = wardrive_files_[wardrive_cursor_];
        if (file.wigle != "Uploaded" && file.wigle != "Queued") tasks.emplace_back(name, "wigle");
        if (file.wdg != "Uploaded" && file.wdg != "Queued") tasks.emplace_back(name, "wdg");
        return start_wardrive_upload(std::move(tasks));
    }
    return start_wardrive_upload({{name, service}});
}

std::size_t BaseViewModel::pending_wardrive_count() const {
    std::size_t count{};
    for (const auto& file : wardrive_files_) {
        if (!file.eligible) continue;
        count += file.wigle != "Uploaded" && file.wigle != "Queued";
        count += file.wdg != "Uploaded" && file.wdg != "Queued";
    }
    return count;
}

std::string BaseViewModel::upload_pending_wardrive() {
    if (wardrive_upload_job_.valid()) return "Upload in progress";
    refresh_wardrive_files();
    std::vector<std::pair<std::string, std::string>> tasks;
    for (const auto& file : wardrive_files_) {
        if (!file.eligible) continue;
        if (file.wigle != "Uploaded" && file.wigle != "Queued") tasks.emplace_back(file.name, "wigle");
        if (file.wdg != "Uploaded" && file.wdg != "Queued") tasks.emplace_back(file.name, "wdg");
    }
    return start_wardrive_upload(std::move(tasks));
}

unsigned BaseViewModel::wardrive_upload_percent() const {
    const auto total = wardrive_progress_.total.load();
    return total ? static_cast<unsigned>(std::min<std::uint64_t>(100, wardrive_progress_.sent.load() * 100 / total)) : 0;
}

std::string BaseViewModel::wardrive_upload_label() const {
    const auto index = wardrive_upload_index_.load();
    if (index >= wardrive_upload_tasks_.size()) return "Finishing uploads";
    const auto& [name, service] = wardrive_upload_tasks_[index];
    return std::to_string(index + 1) + "/" + std::to_string(wardrive_upload_tasks_.size()) + "  " +
        (service == "wigle" ? "WiGLE" : "WDGWars") + "  " + screen_capture_name(name);
}

std::string BaseViewModel::wardrive_upload_phase_label() const {
    const auto phase = wardrive_progress_.phase.load();
    if (phase == 0) return "Preparing log";
    if (phase == 1) return "Sending file";
    const auto started = wardrive_progress_.phase_started_ms.load();
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto seconds = started > 0 && now > started ? (now - started) / 1000 : 0;
    const auto index = wardrive_upload_index_.load();
    const bool wdg = index < wardrive_upload_tasks_.size() && wardrive_upload_tasks_[index].second == "wdg";
    return std::string(phase == 3 ? "WDG job processing " :
                       wdg ? "WDG server processing " : "WiGLE server response ") +
        std::to_string(seconds) + "s";
}

std::string BaseViewModel::start_wardrive_upload(std::vector<std::pair<std::string, std::string>> tasks) {
    if (wardrive_upload_job_.valid()) return "Upload in progress";
    if (tasks.empty()) return "No pending uploads";
    for (const auto& [name, service] : tasks) {
        if (gps_log_.active() && gps_log_.path().filename() == name) return "Stop wardrive first";
        if (service == "wigle" && (!model::credential_saved(model::Credential::WigleName) ||
                                    !model::credential_saved(model::Credential::WigleToken)))
            return "Set WiGLE credentials first";
        if (service == "wdg" && !model::credential_saved(model::Credential::WdgKey))
            return "Set WDGWars API key first";
    }
    const auto active = active_wifi_profile();
    if (active.first.empty()) return "Connect to WiFi first";
    if (!model_.trusted_profile().empty() && active.first != model_.trusted_profile())
        return "Connect to trusted WiFi";
    wardrive_upload_tasks_ = std::move(tasks);
    wardrive_upload_index_ = 0;
    wardrive_progress_.sent = 0;
    wardrive_progress_.total = 0;
    wardrive_progress_.phase = 0;
    wardrive_progress_.phase_started_ms = 0;
    wardrive_progress_.cancel = false;
    try {
        wardrive_upload_job_ = std::async(std::launch::async, [this] {
            unsigned uploaded{}, queued{}, failed{};
            std::string last;
            for (std::size_t i = 0; i < wardrive_upload_tasks_.size(); ++i) {
                if (wardrive_progress_.cancel) return std::string("Upload cancelled");
                wardrive_upload_index_ = i;
                wardrive_progress_.sent = 0;
                wardrive_progress_.total = 0;
                wardrive_progress_.phase = 0;
                wardrive_progress_.phase_started_ms = 0;
                const auto& [name, service] = wardrive_upload_tasks_[i];
                const auto result = platform::wardrive::upload(name, service, &wardrive_progress_);
                last = result.message;
                if (!result.ok) ++failed;
                else if (last.find(" accepted ") != std::string::npos) ++queued;
                else ++uploaded;
            }
            wardrive_upload_index_ = wardrive_upload_tasks_.size();
            if (wardrive_upload_tasks_.size() == 1) return last;
            return std::to_string(uploaded) + " uploaded, " + std::to_string(queued) +
                " queued, " + std::to_string(failed) + " failed";
        });
    } catch (const std::system_error&) { return "Could not start upload"; }
    wardrive_message_ = "Uploading " + std::to_string(wardrive_upload_tasks_.size()) + " service item(s)...";
    wardrive_files_generation_.set(wardrive_files_generation_.value() + 1);
    return wardrive_message_;
}

void BaseViewModel::check_credentials(const std::string& service) {
    if (credential_check_job_.valid()) { resource_error_ = "Check in progress"; return; }
    if (service == "wigle" && (!model::credential_saved(model::Credential::WigleName) ||
                                !model::credential_saved(model::Credential::WigleToken))) {
        resource_error_ = "Set WiGLE credentials first"; return;
    }
    if (service == "wdg" && !model::credential_saved(model::Credential::WdgKey)) {
        resource_error_ = "Set WDGWars API key first"; return;
    }
    credential_check_service_ = service;
    auto& status = service == "wigle" ? wigle_check_ : wdg_check_;
    status = "Checking";
    try {
        credential_check_job_ = std::async(std::launch::async, platform::wardrive::check_credentials, service);
    } catch (const std::system_error&) { status = "Unavailable"; resource_error_ = "Could not start check"; }
}

std::string BaseViewModel::toggle_pcap_capture() {
    if (pcap_storage_busy()) return "Wait for PCAP USB operation to finish";
    if (pcap_capture_.active()) {
        const auto result = pcap_capture_.finalize();
        pcap_status_.set(result.ok ? "P" : "PCAP!");
        pcap_message_ = result.ok ? "Saved " + std::to_string(result.frames) + " frames" :
                                    (result.error.empty() ? "PCAP finalization failed" : result.error);
        refresh_pcap_files();
        if (model_.current_page() == model::AppPage::WifiScan) publish_wifi_scan();
        return result.ok ? pcap_message_ + " to " + result.path : pcap_message_;
    }
    return start_pcap_capture({});
}

std::string BaseViewModel::start_pcap_capture(platform::pcap::Filter filter) {
    if (pcap_storage_busy()) return "Wait for PCAP USB operation to finish";
    auto capture = acquire_monitor_capture();
    if (capture.fd < 0) return capture.error.empty() ? "Monitor capture unavailable" : capture.error;
    const auto error = pcap_capture_.start(capture.fd, model_.reserve_mib(), std::move(filter));
    if (!error.empty()) return error;
    const auto scope = pcap_capture_.filter().scope;
    pcap_status_.set(scope == platform::pcap::Scope::AccessPoint ? "REC AP" :
                     scope == platform::pcap::Scope::Station ? "REC STA" : "REC ALL");
    pcap_message_ = "Recording to " + pcap_capture_.path();
    refresh_pcap_files();
    if (model_.current_page() == model::AppPage::WifiScan) publish_wifi_scan();
    return pcap_message_;
}

std::string BaseViewModel::toggle_selected_pcap_capture() {
    if (!pcap_action_selected()) return "Select a device first";
    const bool pineapple = wifi_view_ == 12;
    if (pineapple && pineapple_cursor_ >= pineapple_items_.size()) return "Select a candidate first";
    if (!pineapple && wifi_scan_detail_index_ >= wifi_networks_.size()) return "Select an AP or station first";
    const auto* ap = pineapple ? nullptr : &wifi_networks_[wifi_scan_detail_index_];
    const bool station = wifi_view_ == 5;
    if (station && wifi_client_index_ >= ap->clients.size()) return "Select a station first";
    const auto scope = station ? platform::pcap::Scope::Station : platform::pcap::Scope::AccessPoint;
    const auto& mac = pineapple ? pineapple_items_[pineapple_cursor_].mac :
        station ? ap->clients[wifi_client_index_].mac : ap->bssid;
    if (pcap_capture_.active()) {
        if (pcap_recording_target(scope, mac)) {
            const auto result = toggle_pcap_capture();
            publish_wifi_scan();
            return result;
        }
        return "Stop the current PCAP first";
    }
    const int mhz = pineapple ? pineapple_items_[pineapple_cursor_].frequency_mhz : ap->frequency_mhz;
    if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), static_cast<unsigned>(mhz)) == wifi_frequencies_.end())
        return "AP channel not available";
    if (wifi_hop_job_.valid()) { wifi_hop_job_.wait(); wifi_hop_job_.get(); }
    const auto tuned = tune_monitor_recoverable(static_cast<unsigned>(mhz));
    if (tuned != "OK") return tuned;
    wifi_tuned_frequency_ = static_cast<unsigned>(mhz);
    wifi_tune_failed_frequency_ = 0;
    wifi_hop_tick_ = lv_tick_get();
    const auto result = start_pcap_capture({scope, mac, mhz});
    if (pcap_capture_.active()) wifi_scan_error_.clear();
    publish_wifi_scan();
    return result;
}
void BaseViewModel::toggle_page() { stop_wifi_capture(); model_.toggle_page(); publish_navigation(); }
const char* BaseViewModel::marauder_menu_title() const { return marauder_menu_.title(); }
std::size_t BaseViewModel::marauder_menu_item_count() const { return marauder_menu_.item_count(); }
const model::MarauderMenuItem& BaseViewModel::marauder_menu_item(std::size_t index) const {
    return marauder_menu_.item(index);
}
std::size_t BaseViewModel::marauder_menu_selected_index() const { return marauder_menu_.selected_index(); }
bool BaseViewModel::marauder_menu_at_root() const { return !marauder_menu_.can_go_back(); }
bool BaseViewModel::marauder_menu_can_go_back() const { return marauder_menu_.can_go_back(); }
void BaseViewModel::move_menu_focus(int dx, int dy) {
    pending_uuid_.clear(); pending_network_.clear(); resource_error_.clear();
    const auto previous = marauder_menu_.selected_index();
    marauder_menu_.move(dx, dy);
    if (previous != marauder_menu_.selected_index())
        marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}
namespace {
bool credential_action(model::MarauderMenuAction action, model::Credential& field) {
    using A = model::MarauderMenuAction;
    switch (action) {
        case A::WigleName: field = model::Credential::WigleName; return true;
        case A::WigleToken: field = model::Credential::WigleToken; return true;
        case A::WdgKey: field = model::Credential::WdgKey; return true;
        case A::ClusterKey: field = model::Credential::ClusterKey; return true;
        default: return false;
    }
}
}

void BaseViewModel::credential_key(uint32_t key) {
    if (!credential_open_) return;
    if (key == LV_KEY_ESC) credential_open_ = false;
    else if (key == LV_KEY_ENTER) {
        if (credential_input_.empty() && !clear_credential_) return;
        if (model::store_credential(credential_field_, credential_input_)) {
            credential_open_ = false;
            if (credential_field_ == model::Credential::WdgKey) wdg_check_ = "Not checked";
            else if (credential_field_ != model::Credential::ClusterKey) wigle_check_ = "Not checked";
            if (credential_field_ == model::Credential::ClusterKey && clear_credential_)
                model_.set_cluster_encryption(false);
        }
        else credential_prompt_ = "Save failed. Enter to retry.";
    } else if (key == LV_KEY_DEL && credential_input_.empty()) {
        clear_credential_ = true;
        credential_prompt_ = "Enter to remove saved value";
    } else if (key == LV_KEY_BACKSPACE) {
        if (!credential_input_.empty()) credential_input_.pop_back();
    } else if (key >= 33 && key <= 126 && credential_input_.size() < 512) {
        credential_input_.push_back(static_cast<char>(key));
        clear_credential_ = false;
        credential_prompt_ = "Enter to save";
    } else return;
    if (!credential_open_) {
        std::fill(credential_input_.begin(), credential_input_.end(), '\0');
        credential_input_.clear();
    }
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}

std::string BaseViewModel::collection_warning(model::RadioRequirement requirement) const {
    using Requirement = model::RadioRequirement;
    if (requirement == Requirement::None) return {};
    if (requirement == Requirement::Bluetooth) return bluetooth_collection_warning();
    if (adapters_.empty()) return "No WiFi interfaces detected";
    if (model_.selected_adapter_id().empty()) return "Select a WiFi adapter first";
    const auto selected = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
        return adapter.stable_id == model_.selected_adapter_id();
    });
    if (selected == adapters_.end()) return "Selected adapter unavailable";
    const std::string path = "/sys/class/net/" + selected->interface_name + "/";
    std::string index;
    if (!(std::ifstream(path + "ifindex") >> index) || index != selected->ifindex)
        return "Selected adapter unavailable";
    if (requirement == Requirement::Selected) return {};
    if (monitor_job_.valid()) return "Radio mode is changing";
    int type{};
    if (!(std::ifstream(path + "type") >> type)) return "Cannot verify adapter mode";
    const bool monitor = type == 801 || type == 802 || type == 803;
    if (requirement == Requirement::Managed && monitor) return "Turn monitor mode off for AP scans";
    if (requirement == Requirement::Monitor && !monitor)
        return selected->monitor_mode == platform::wireless::CapabilityState::Unsupported ?
            "Select a monitor-capable adapter" : "Enable monitor mode first";
    return {};
}

std::string BaseViewModel::bluetooth_collection_warning() const {
    if (radio_busy()) return "Bluetooth adapters are updating";
    const auto devices = bluetooth_adapter_indices();
    if (devices.empty()) return "No Bluetooth interfaces detected";
    const auto& saved = model_.selected_bluetooth_id();
    if (saved.empty()) return "Select a Bluetooth adapter first";
    const auto selected = std::find_if(devices.begin(), devices.end(), [&](std::size_t index) {
        return radio_list_.devices[index].id == saved;
    });
    if (selected == devices.end()) return "Selected Bluetooth adapter unavailable";
    if (radio_list_.devices[*selected].state != "On") return "Enable selected Bluetooth adapter";
#if defined(__linux__) && !USE_DESKTOP
    if (!std::ifstream("/sys/class/bluetooth/" + radio_list_.devices[*selected].name + "/uevent"))
        return "Selected Bluetooth adapter unavailable";
#endif
    return {};
}

bool BaseViewModel::bluetooth_cached(uint32_t filter, bool device_list) const {
    if (!model_.selected_bluetooth_id().empty() &&
        bluetooth_adapter_id_ != model_.selected_bluetooth_id()) return false;
    if (device_list) return !bluetooth_devices_.empty();
    return filter && std::any_of(bluetooth_devices_.begin(), bluetooth_devices_.end(),
        [filter](const auto& item) { return (item.classification.matches & filter) != 0; });
}

std::string BaseViewModel::wardrive_wifi_warning() const {
    if (adapters_.empty()) return "No WiFi interfaces detected";
    const auto& selected_id = model_.selected_adapter_id();
    const auto selected = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& item) {
        return item.stable_id == selected_id;
    });
    const auto eligible = [&](const auto& adapter) {
        if (adapter.monitor_mode != platform::wireless::CapabilityState::Supported ||
            adapter.frequencies.empty()) return false;
        const std::string path = "/sys/class/net/" + adapter.interface_name + "/ifindex";
        std::string index;
        if (!(std::ifstream(path) >> index) || index != adapter.ifindex) return false;
        const auto use = platform::wireless::connection_use(adapter.interface_name);
        return use != platform::wireless::ConnectionUse::Connected &&
               use != platform::wireless::ConnectionUse::Hotspot;
    };
    const auto link_eligible = [&](const auto& adapter) {
        return eligible(adapter) && std::find(adapter.frequencies.begin(), adapter.frequencies.end(),
            platform::cluster::ControlFrequencyMHz) != adapter.frequencies.end();
    };
    bool link = false;
    if (model_.wardrive_link_id().empty())
        link = std::any_of(adapters_.begin(), adapters_.end(), link_eligible);
    else {
        const auto preferred = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
            return adapter.stable_id == model_.wardrive_link_id();
        });
        link = preferred != adapters_.end() && link_eligible(*preferred);
    }
    if (model_.wardrive_mode() == model::WardriveMode::Cluster)
        return link ? std::string{} : "No idle channel 6 Core link radio";
    const bool local = model_.wardrive_all_idle_adapters() ?
        std::any_of(adapters_.begin(), adapters_.end(), eligible) :
        selected != adapters_.end() && eligible(*selected);
    if (local || (model_.wardrive_mode() == model::WardriveMode::Auto && link)) return {};
    if (selected_id.empty() && !model_.wardrive_all_idle_adapters())
        return "Select a WiFi adapter first";
    return "No idle monitor-capable WiFi adapter";
}

void BaseViewModel::marauder_menu_activate() {
    using Action = model::MarauderMenuAction;
    const auto action = marauder_menu_.activate();
    resource_error_.clear();
    if (action == Action::Brightness) {
        if (light_max_ <= 0 || original_light_ < 0) resource_error_ = "Backlight unavailable";
        else if (!model_.cycle_brightness()) resource_error_ = "Could not save preference";
        else if (!set_light(model_.brightness() ? std::max(1, light_max_ * static_cast<int>(model_.brightness()) / 100) : original_light_))
            resource_error_ = "Backlight write failed";
    }
    if (action == Action::DimDelay && !model_.cycle_dim()) resource_error_ = "Could not save preference";
    if (action == Action::Reserve && !model_.cycle_reserve()) resource_error_ = "Could not save preference";
    if (action == Action::UploadPolicy) choose_upload_policy();
    if (action == Action::CheckWigle) check_credentials("wigle");
    if (action == Action::CheckWdg) check_credentials("wdg");
    if (credential_action(action, credential_field_)) {
        credential_open_ = true;
        clear_credential_ = false;
        credential_prompt_ = model::credential_saved(credential_field_) ?
            "Type replacement or Del to remove" : "Type a new value";
    }
    if (action == Action::CycleStorage || action == Action::CycleCache) {
        const bool storage = action == Action::CycleStorage;
        const bool saved = storage ? model_.cycle_storage() : model_.cycle_cache();
        if (saved && !storage) lv_image_cache_resize(model_.cache_kib() * 1024U, true);
        resource_message_ = !saved ? "Could not save preference" : !storage ? "Image cache limit applied" :
            model_.screenshots_in_documents() ? "~/Documents/Marauder" : "~/Pictures/Screenshots";
    }
    if (action == model::MarauderMenuAction::CycleBatteryDisplay) {
        model_.cycle_battery_display();
        battery_display_subject_.set(static_cast<int>(model_.battery_display()));
    }
    if (action == Action::CycleCensor) {
        if (!model_.toggle_censor()) resource_error_ = "Could not save censor setting";
        else {
            publish_adapter_detail();
            inventory_generation_.set(inventory_generation_.value() + 1);
            pcap_files_generation_.set(pcap_files_generation_.value() + 1);
        }
    }
    if (action == Action::CycleTrafficSource && !model_.cycle_traffic_source())
        resource_error_ = "Could not save graph source";
    if (action == Action::ToggleExpansionUsb) {
        const bool previous = model_.expansion_usb_enabled();
        if (!expansion_usb_.apply(!previous)) resource_error_ = expansion_usb_.error();
        else if (!model_.set_expansion_usb_enabled(!previous)) {
            if (!expansion_usb_.apply(previous)) resource_error_ = "Could not save or restore expansion USB";
            else resource_error_ = "Could not save expansion USB setting";
        }
    }
    if (action == Action::ToggleGnssBackup) {
        if (!model_.set_gnss_backup_on_exit(!model_.gnss_backup_on_exit()))
            resource_error_ = "Could not save GNSS backup setting";
        else resource_message_ = model_.gnss_backup_on_exit() ?
            "ZeroHub GPS sleeps on exit; power off hub and J6" : "Automatic GNSS backup off";
    }
    if (action == Action::CycleWardriveDwell && !model_.cycle_wardrive_dwell())
        resource_error_ = "Could not save channel dwell";
    if (action == Action::ToggleWardriveSmartWeighting && !model_.toggle_wardrive_smart_weighting())
        resource_error_ = "Could not save smart weighting";
    if (action == Action::CycleWardrivePriority && !model_.cycle_wardrive_priority())
        resource_error_ = "Could not save channel priority";
    if (action == Action::CycleWardriveAdapters && !model_.cycle_wardrive_adapters())
        resource_error_ = "Could not save adapter policy";
    if (action == Action::CycleWardriveMode && !model_.cycle_wardrive_mode())
        resource_error_ = "Could not save cluster mode";
    if (action == Action::CycleClusterEncryption) {
        if (!model_.cluster_encryption() && !model::credential_saved(model::Credential::ClusterKey))
            resource_error_ = "Set the C5 shared key first";
        else if (!model_.set_cluster_encryption(!model_.cluster_encryption()))
            resource_error_ = "Could not save encryption mode";
    }
    if (action == Action::CycleWardriveLink) {
        std::vector<std::string> candidates{""};
        for (const auto& adapter : adapters_) {
            if (adapter.monitor_mode != platform::wireless::CapabilityState::Supported ||
                std::find(adapter.frequencies.begin(), adapter.frequencies.end(),
                          platform::cluster::ControlFrequencyMHz) == adapter.frequencies.end()) continue;
            const auto use = platform::wireless::connection_use(adapter.interface_name);
            if (use == platform::wireless::ConnectionUse::Connected ||
                use == platform::wireless::ConnectionUse::Hotspot) continue;
            candidates.push_back(adapter.stable_id);
        }
        const auto current = std::find(candidates.begin(), candidates.end(), model_.wardrive_link_id());
        const auto index = current == candidates.end() ? 0 :
            (static_cast<std::size_t>(current - candidates.begin()) + 1) % candidates.size();
        if (!model_.set_wardrive_link_id(candidates[index]))
            resource_error_ = "Could not save core link radio";
    }
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
    switch (action) {
        case model::MarauderMenuAction::OpenWifiScan:
            show_wifi_scan_page();
            break;
        case model::MarauderMenuAction::OpenLanHosts:
            show_lan_hosts_page();
            break;
        case model::MarauderMenuAction::OpenLanServices:
            show_lan_hosts_page(true);
            break;
        case model::MarauderMenuAction::OpenLanActivity:
            show_lan_activity_page();
            break;
        case model::MarauderMenuAction::OpenLanUdp:
            show_lan_udp_page();
            break;
        case model::MarauderMenuAction::OpenStations:
            show_station_inventory_page();
            break;
        case model::MarauderMenuAction::OpenProbeRequests:
            show_probe_requests_page(false);
            break;
        case model::MarauderMenuAction::OpenReconSessions:
            show_recon_sessions_page();
            break;
        case model::MarauderMenuAction::OpenLanSessions:
            show_evidence_files_page(platform::evidence::Kind::Lan);
            break;
        case model::MarauderMenuAction::OpenBluetoothEvidence:
            show_evidence_files_page(platform::evidence::Kind::Bluetooth);
            break;
        case model::MarauderMenuAction::OpenDeauth:
            show_deauth_page();
            break;
        case model::MarauderMenuAction::OpenChannelSwitch:
            show_csa_page();
            break;
        case model::MarauderMenuAction::OpenRidBroadcast:
            show_rid_broadcast_page();
            break;
        case model::MarauderMenuAction::OpenKarma:
            show_karma_page();
            break;
        case model::MarauderMenuAction::OpenEvilPortal:
            show_evil_portal_page();
            break;
        case model::MarauderMenuAction::OpenRawCapture:
            show_raw_capture_page();
            break;
        case Action::OpenChannelAnalyzer: show_channel_page(false); break;
        case Action::OpenChannelSummary: show_channel_page(true); break;
        case Action::OpenPwnagotchi: show_pwnagotchi_page(); break;
        case Action::OpenBluetoothRaw: show_bluetooth_page(0); break;
        case Action::OpenBluetoothAnalyzer: show_bluetooth_activity_page(); break;
        case Action::OpenBluetoothDevices: show_bluetooth_page(0, true); break;
        case Action::OpenBluetoothAdapters: show_bluetooth_adapters_page(); break;
        case Action::OpenBluetoothFindMy: show_bluetooth_page(platform::ble::bit(platform::ble::Kind::FindMy)); break;
        case Action::OpenBluetoothIBeacon: show_bluetooth_page(platform::ble::bit(platform::ble::Kind::IBeacon)); break;
        case Action::OpenBluetoothFlipper: show_bluetooth_page(platform::ble::bit(platform::ble::Kind::Flipper)); break;
        case Action::OpenBluetoothFlock: show_bluetooth_page(platform::ble::bit(platform::ble::Kind::Flock)); break;
        case Action::OpenBluetoothMeta: show_bluetooth_page(platform::ble::bit(platform::ble::Kind::Meta)); break;
        case Action::OpenBluetoothSerial: show_bluetooth_page(platform::ble::bit(platform::ble::Kind::SerialModule)); break;
        case Action::OpenBluetoothSwiftPair: show_bluetooth_swift_pair_page(); break;
        case Action::OpenBluetoothAppleJuice: show_bluetooth_apple_juice_page(); break;
        case Action::OpenBluetoothFindMySound: show_find_my_sound_page(); break;
        case model::MarauderMenuAction::OpenRemoteId:
            show_remote_id_page();
            break;
        case Action::OpenGpsInfo: show_gps_tool(GpsTool::Info); break;
        case Action::OpenWardrive: show_gps_tool(GpsTool::Wardrive); break;
        case Action::OpenWardriveStats: show_wardrive_stats_page(); break;
        case Action::OpenGeofences: show_geofences_page(); break;
        case Action::OpenGpsTrack: show_gps_tool(GpsTool::Track); break;
        case model::MarauderMenuAction::OpenPineapple:
            show_pineapple_page();
            break;
        case model::MarauderMenuAction::OpenAdapters:
            show_adapters_page();
            break;
        case model::MarauderMenuAction::OpenDiagnostics:
            show_diagnostics_page();
            break;
        case Action::OpenUpdates:
            show_updates_page();
            break;
        case Action::OpenC5Firmware:
            show_c5_firmware_page();
            break;
        case model::MarauderMenuAction::OpenActivity:
            model_.set_current_page(model::AppPage::Activity);
            publish_navigation();
            break;
        case Action::OpenTraffic:
            model_.set_current_page(model::AppPage::Traffic);
            publish_navigation();
            break;
        case Action::OpenPcapFiles:
            show_pcap_files_page();
            break;
        case Action::OpenWardriveFiles:
            show_wardrive_files_page();
            break;
        case Action::OpenPortalFiles:
            show_portal_files_page();
            break;
        case Action::OpenPortalCredentials:
            show_portal_credentials_page();
            break;
        case Action::ImportCredentials:
            show_credential_import_page();
            break;
        case Action::OpenMapPacks:
            show_map_packs_page();
            break;
        case Action::OpenRadioSetup:
            show_radio_setup_page();
            break;
        case Action::WigleName:
        case Action::WigleToken:
        case Action::WdgKey:
        case Action::ClusterKey:
        case Action::CheckWigle:
        case Action::CheckWdg:
        case Action::CycleStorage:
        case Action::Brightness:
        case Action::DimDelay:
        case Action::Reserve:
        case Action::UploadPolicy:
        case Action::CycleCache:
        case Action::CycleTrafficSource:
        case Action::ToggleExpansionUsb:
        case Action::ToggleGnssBackup:
        case Action::CycleWardriveDwell:
        case Action::ToggleWardriveSmartWeighting:
        case Action::CycleWardrivePriority:
        case Action::CycleWardriveAdapters:
        case Action::CycleWardriveMode:
        case Action::CycleWardriveLink:
        case Action::CycleClusterEncryption:
        case model::MarauderMenuAction::CycleBatteryDisplay:
        case model::MarauderMenuAction::None:
            break;
    }
}
const char* BaseViewModel::settings_message() const {
    if (!resource_error_.empty()) return resource_error_.c_str();
    if (!pending_uuid_.empty()) return "Enter to trust WiFi";
    if (marauder_menu_.current_menu() == model::MarauderMenuId::FilesAndMemory ||
        marauder_menu_.current_menu() == model::MarauderMenuId::Device) return resource_message_.c_str();
    return "";
}

std::string BaseViewModel::setting_value(model::MarauderMenuAction action) const {
    using Action = model::MarauderMenuAction;
    if (action == Action::Brightness) return model_.brightness() ? std::to_string(model_.brightness()) + "%" : "System";
    if (action == Action::DimDelay) return model_.dim_seconds() ? std::to_string(model_.dim_seconds()) + " sec" : "Never";
    if (action == Action::Reserve) return model_.reserve_mib() ? std::to_string(model_.reserve_mib()) + " MiB" : "Off";
    if (action == Action::CycleTrafficSource) return model_.traffic_monitor_source() ? "Monitor" : "Adapter";
    if (action == Action::ToggleExpansionUsb)
        return expansion_usb_.available() ?
            (expansion_usb_.usb_enabled() ? "USB" : "GPIO") : "Unavailable";
    if (action == Action::ToggleGnssBackup)
        return model_.gnss_backup_on_exit() ? "On / ZeroHub" : "Off";
    if (action == Action::CycleWardriveDwell) return std::to_string(model_.wardrive_dwell_ms()) + " ms";
    if (action == Action::ToggleWardriveSmartWeighting)
        return model_.wardrive_smart_weighting() ? "On (local)" : "Off";
    if (action == Action::CycleWardriveAdapters)
        return model_.wardrive_all_idle_adapters() ? "All idle" : "Selected";
    if (action == Action::CycleWardriveMode)
        return model_.wardrive_mode() == model::WardriveMode::Auto ? "Auto + local" :
               model_.wardrive_mode() == model::WardriveMode::Local ? "Local only" : "Nodes only";
    if (action == Action::CycleWardriveLink) {
        if (model_.wardrive_link_id().empty()) return "Auto";
        const auto selected = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
            return adapter.stable_id == model_.wardrive_link_id();
        });
        return selected == adapters_.end() ? "Missing" : selected->interface_name;
    }
    if (action == Action::CycleWardrivePriority) {
        constexpr const char* profiles[] = {"Even", "1/6/11", "1/5/9/13", "5G low", "5G high"};
        return profiles[model_.wardrive_priority()];
    }
    if (action == Action::UploadPolicy) return !pending_uuid_.empty() ? screen_name(pending_network_) :
        model_.trusted_profile().empty() ? "Manual" : "Trusted WiFi";
    if (action == Action::CheckWigle) return wigle_check_;
    if (action == Action::CheckWdg) return wdg_check_;
    if (action == Action::CycleClusterEncryption)
        return model_.cluster_encryption() ? "On" : "Off";
    if (action == Action::CycleCensor) return model_.censor_enabled() ? "On" : "Off";
    model::Credential field;
    if (credential_action(action, field)) return model::credential_saved(field) ? "Saved" : "Not set";
    if (action == model::MarauderMenuAction::CycleBatteryDisplay) return model::battery_display_name(model_.battery_display());
    if (action == model::MarauderMenuAction::CycleStorage)
        return model_.screenshots_in_documents() ? "Documents" : "Pictures";
    if (action == model::MarauderMenuAction::CycleCache)
        return model_.cache_kib() ? std::to_string(model_.cache_kib()) + " KiB" : "Off";
    return {};
}

void BaseViewModel::load_radios(std::string key, bool enabled, bool restore_saved, bool announce) {
    if (radio_busy()) return;
    radio_refresh_tick_ = lv_tick_get();
    if (announce) radio_list_.message = key.empty() ? "Refreshing" : "Applying";
    try {
        radio_job_ = std::async(std::launch::async, platform::read_radios, std::move(key), enabled,
                                radio_session_, restore_saved);
    } catch (const std::system_error&) { radio_list_.message = "Worker unavailable"; }
    if (announce) marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}

void BaseViewModel::refresh_radios() { load_radios({}, false); }

void BaseViewModel::move_radio(int direction) {
    if (radios().empty()) return;
    if (direction < 0 && radio_cursor_ > 0) --radio_cursor_;
    if (direction > 0 && radio_cursor_ + 1 < radios().size()) ++radio_cursor_;
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}

void BaseViewModel::toggle_radio() {
    if (radios().empty()) return;
    const auto& radio = radios()[radio_cursor_];
    if (radio_busy()) return;
    if (radio.kind == "GPS") {
        if (gnss_power_job_.valid()) {
            radio_list_.message = "Wait for GNSS backup to finish";
            return;
        }
        const auto next = gps_id_ == radio.id ? std::string{} : radio.id;
        if (!model::save_gps_id(next)) {
            radio_list_.message = "Could not save GPS";
        } else if (next.empty()) {
            gps_session_.stop();
            gps_id_.clear();
            gps_status_.set("Off");
            radio_list_.message = "GPS released";
        } else if (gps_session_.start(radio.id)) {
            gps_id_ = radio.id;
            gps_status_.set("Wait");
            radio_list_.message = "GPS selected";
        } else {
            gps_id_ = next;
            gps_status_.set("Unavailable");
            radio_list_.message = "GPS reader unavailable";
        }
        sync_gps_rows();
        marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
        return;
    }
    if (radio.state == "On" || radio.state == "Off") load_radios(radio.id, radio.state == "Off");
}

void BaseViewModel::update_gps_status() {
    const auto state = gps_session_.poll();
    if (!state.empty()) {
        gps_status_.set(state.c_str());
        if (model_.current_page() == model::AppPage::RemoteId) publish_remote();
        if (model_.current_page() == model::AppPage::GpsTool)
            gps_tool_generation_.set(gps_tool_generation_.value() + 1);
    }
}

void BaseViewModel::prepare_gnss_backup() {
    if (gnss_power_job_.valid()) return;
    if (gps_id_.empty()) {
        gps_tool_message_ = "Select ZeroHub GPS in Device > Radio Setup";
    } else if (std::none_of(radio_list_.devices.begin(), radio_list_.devices.end(), [&](const auto& radio) {
                   return radio.kind == "GPS" && radio.id == gps_id_ && radio.location == "External UART";
               })) {
        gps_tool_message_ = "Backup requires the ZeroHub external UART GPS";
    } else {
        gps_session_.stop();
        gps_status_.set("Wait");
        gps_tool_message_ = "Preparing GNSS backup...";
        try {
            gnss_power_job_ = std::async(std::launch::async, [] { return platform::gps::prepare_backup(); });
        } catch (const std::system_error&) {
            gps_tool_message_ = "GNSS backup worker unavailable";
            (void)gps_session_.start(gps_id_);
        }
    }
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}

void BaseViewModel::finish_gnss_power() {
    if (!gnss_power_job_.valid() ||
        gnss_power_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        const auto result = gnss_power_job_.get();
        gnss_backup_ready_ = result.success;
        gps_tool_message_ = result.message;
    } catch (const std::exception&) {
        gnss_backup_ready_ = false;
        gps_tool_message_ = "GNSS backup failed";
    }
    if (gnss_backup_ready_) gps_status_.set("Backup");
    else if (!gps_id_.empty()) gps_status_.set(gps_session_.start(gps_id_) ? "Wait" : "Unavailable");
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}

void BaseViewModel::wake_gnss() {
    if (gnss_power_job_.valid()) return;
    if (gps_id_.empty()) gps_tool_message_ = "Select ZeroHub GPS in Device > Radio Setup";
    else if (std::none_of(radio_list_.devices.begin(), radio_list_.devices.end(), [&](const auto& radio) {
                 return radio.kind == "GPS" && radio.id == gps_id_ && radio.location == "External UART";
             })) gps_tool_message_ = "Wake requires the ZeroHub external UART GPS";
    else {
        gnss_backup_ready_ = false;
        gps_status_.set(gps_session_.start(gps_id_, true) ? "Wait" : "Unavailable");
        gps_tool_message_ = "Waking GNSS; waiting for receiver data";
    }
    gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}

void BaseViewModel::sync_gps_rows() {
    auto& rows = radio_list_.devices;
    rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& d) {
        return d.kind == "GPS" && d.name == "Saved GPS";
    }), rows.end());
    bool found = false;
    for (auto& d : rows) {
        if (d.kind != "GPS") continue;
        d.state = d.id == gps_id_ ? "On" : "Off";
        found |= d.id == gps_id_;
    }
    if (!gps_id_.empty() && !found)
        rows.push_back({gps_id_, "GPS", "Saved GPS", "Disconnected", "Waiting for receiver",
                        "Enter to disable", "", "On", ""});
    if (radio_cursor_ >= rows.size()) radio_cursor_ = rows.empty() ? 0 : rows.size() - 1;
}

void BaseViewModel::finish_radio_setting() {
    if (!radio_busy() || radio_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto selected = radios().empty() ? std::string{} : radios()[radio_cursor_].id;
    const auto bluetooth_indices = bluetooth_adapter_indices();
    const std::string highlighted_bluetooth_id = bluetooth_radio_cursor_ < bluetooth_indices.size() ?
        radios()[bluetooth_indices[bluetooth_radio_cursor_]].id : model_.selected_bluetooth_id();
    try { radio_list_ = radio_job_.get(); }
    catch (const std::exception&) { radio_list_ = {"Radio request failed", {}}; }
    sync_gps_rows();
    radio_cursor_ = 0;
    for (std::size_t i = 0; i < radios().size(); ++i) {
        if (radios()[i].id == selected) { radio_cursor_ = i; break; }
    }
    if (model_.current_page() == model::AppPage::BluetoothAdapters) {
        const auto indices = bluetooth_adapter_indices();
        bluetooth_radio_cursor_ = 0;
        for (std::size_t i = 0; i < indices.size(); ++i)
            if (radios()[indices[i]].id == highlighted_bluetooth_id) {
                bluetooth_radio_cursor_ = i;
                break;
            }
    }
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
}

bool BaseViewModel::marauder_menu_back() {
    pending_uuid_.clear(); pending_network_.clear(); resource_error_.clear();
    if (!marauder_menu_.back()) return false;
    marauder_menu_generation_subject_.set(marauder_menu_generation_subject_.value() + 1);
    return true;
}

void BaseViewModel::refresh_diagnostics() {
    diagnostics_snapshot_ = platform::diagnostics::collect();
    system_info_.refresh_counts(diagnostics_snapshot_.network_interfaces.size(),
                                diagnostics_snapshot_.usb_devices.size(),
                                diagnostics_snapshot_.peripheral_nodes.size(),
                                diagnostics_snapshot_.tools.size());    const auto summary = platform::diagnostics::dashboard_summary(diagnostics_snapshot_);
    dashboard_summary_subject_.set(summary.c_str());
    publish_diagnostics();
    refresh_adapters();
}

void BaseViewModel::previous_system_info_page() { system_info_.previous_page(); publish_diagnostics(); }
void BaseViewModel::next_system_info_page() { system_info_.next_page(); publish_diagnostics(); }
void BaseViewModel::toggle_system_info_details() { system_info_.toggle_details(); publish_diagnostics(); }

void BaseViewModel::publish_diagnostics() {
    const auto text = format::system_info_page(diagnostics_snapshot_, system_info_);
    diagnostics_detail_subject_.set(text.c_str());
    diagnostics_generation_subject_.set(diagnostics_generation_subject_.value() + 1);
}

void BaseViewModel::toggle_monitor() {
    if (attack_kind_ != AttackKind::None) {
        request_attack_stop("Adapter mode change requested");
        adapter_error_ = "Wait for attack to stop before changing adapter mode";
        publish_adapter_detail();
        return;
    }
    if (monitor_busy() || highlighted_adapter_ >= adapters_.size()) return;
    const auto& adapter = adapters_[highlighted_adapter_];
    if (adapter.stable_id != model_.selected_adapter_id()) adapter_error_ = "Select adapter first";
    else if (wifi_scan_running_) adapter_error_ = "Leave Access Points first";
    else if (pcap_capture_.active() && !monitor_owner_.empty()) adapter_error_ = "Stop PCAP capture first";
    else if (monitor_owner_.empty() && adapter.monitor_mode != platform::wireless::CapabilityState::Supported)
        adapter_error_ = "Monitor support unavailable";
    else {
        const bool start = !active_monitor_ids_.count(adapter.stable_id);
        const auto name = adapter.interface_name;
        const auto id = adapter.stable_id;
        auto identity = monitor_identity(adapter, false);
        auto* session = &monitor_session_for(id);
        monitor_owner_ = adapter.stable_id;
        try {
            monitor_job_ = std::async(std::launch::async, [session, identity, start] {
                MonitorJobResult result;
                result.message = start ? session->start(identity) : session->stop();
                auto live = platform::wireless::enumerate_identity();
                const auto adapter = std::find_if(live.adapters.begin(), live.adapters.end(), [&](const auto& item) {
                    return item.stable_id == identity.stable_id && monitor_identity(item, start) == identity;
                });
                const auto health = session->health();
                result.generation = health.generation;
                result.confirmed = adapter != live.adapters.end() &&
                    adapter->monitor_status == (start ? "On" : "Off") &&
                    (!start || (health.ready && health.identity == identity));
                if (adapter != live.adapters.end()) result.adapter = *adapter;
                if (!result.confirmed && start) (void)session->stop();
                return result;
            });
            monitor_pending_id_ = id;
            monitor_pending_name_ = name;
            monitor_pending_ifindex_ = adapter.ifindex;
            monitor_target_on_ = start;
            monitor_started_tick_ = lv_tick_get();
            monitor_status_tick_ = 0;
            adapter_error_ = "Switching radio mode...";
        } catch (const std::system_error&) {
            if (start) monitor_owner_.clear();
            monitor_pending_name_.clear();
            monitor_pending_ifindex_.clear();
            adapter_error_ = "Cannot switch mode now";
        }
    }
    publish_adapter_detail();
}

void BaseViewModel::refresh_adapters() {
    // A capability probe runs `iw phy info`; keep it off the UI timer while a
    // mode switch is underway. The adapter list is already loaded at this point.
    if (monitor_busy() && !adapters_.empty()) {
        refresh_pending_monitor_status();
        return;
    }
    auto catalog = platform::wireless::enumerate();
    adapters_ = std::move(catalog.adapters);
    adapter_error_ = std::move(catalog.error);
    if (adapters_.empty()) {
        highlighted_adapter_ = 0;
    } else if (highlighted_adapter_ >= adapters_.size()) {
        highlighted_adapter_ = adapters_.size() - 1;
    }
    const auto saved = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
        return adapter.stable_id == model_.selected_adapter_id();
    });
    if (saved != adapters_.end()) highlighted_adapter_ = saved - adapters_.begin();
    adapter_details_expanded_ = false;
    publish_adapter_detail();
}

void BaseViewModel::refresh_pending_monitor_status() {
    if (monitor_pending_name_.empty()) return;
    const auto found = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
        return adapter.interface_name == monitor_pending_name_;
    });
    if (found == adapters_.end()) return;
    const auto previous = found->monitor_status;
    platform::wireless::refresh_link_state(*found);
    const bool observed_target = found->monitor_status == (monitor_target_on_ ? "On" : "Off");
    const auto seconds = lv_tick_elaps(monitor_started_tick_) / 1000;
    const std::string progress = observed_target ?
        (monitor_target_on_ ? "Monitor on - confirming" : "Monitor off - confirming") :
        "Switching radio mode " + std::to_string(seconds) + "s";
    if (previous != found->monitor_status || adapter_error_ != progress) {
        adapter_error_ = progress;
        publish_adapter_detail();
    }
}

void BaseViewModel::previous_adapter() {
    if (adapters_.empty()) return;
    highlighted_adapter_ = highlighted_adapter_ == 0 ? adapters_.size() - 1 : highlighted_adapter_ - 1;
    adapter_details_expanded_ = false;
    publish_adapter_detail();
}

void BaseViewModel::next_adapter() {
    if (adapters_.empty()) return;
    highlighted_adapter_ = (highlighted_adapter_ + 1) % adapters_.size();
    adapter_details_expanded_ = false;
    publish_adapter_detail();
}

void BaseViewModel::select_highlighted_adapter() {
    if (adapters_.empty()) return;
    const auto& adapter = adapters_[highlighted_adapter_];
    if (attack_kind_ != AttackKind::None) {
        request_attack_stop("Adapter change requested");
        adapter_error_ = "Wait for attack to stop before changing adapter";
        publish_adapter_detail();
        return;
    }
    const bool changed = model_.selected_adapter_id() != adapter.stable_id;
    if (!model_.set_selected_adapter_id(adapter.stable_id)) {
        adapter_error_ = "Could not save WiFi selection";
        publish_adapter_detail();
        return;
    }
    adapter_error_.clear();
    monitor_owner_ = active_monitor_ids_.count(adapter.stable_id) ? adapter.stable_id : "";
    if (changed) {
        wifi_networks_.clear();
        wifi_search_.clear();
        wifi_search_editing_ = false;
        stations_.clear();
        probe_requests_.clear();
        pineapple_items_.clear();
        pineapple_tracker_.clear();
        wifi_scan_interface_.clear();
        wifi_scan_error_.clear();
        wifi_scan_detail_index_ = 0;
        wifi_scan_details_expanded_ = false;
        wifi_view_ = 0;
        wifi_info_tab_ = 0;
    }
    publish_adapter_detail();
    publish_wifi_scan();
}

void BaseViewModel::toggle_adapter_details() {
    adapter_details_expanded_ = !adapter_details_expanded_;
    publish_adapter_detail();
}

void BaseViewModel::start_wardrive_capture(bool clear_results) {
    stop_wifi_capture();
    const auto mode = model_.wardrive_mode();
    const bool encrypt_c5 = mode != model::WardriveMode::Local && model_.cluster_encryption();
    platform::cluster::Lmk lmk{};
    if (encrypt_c5) {
        auto key = model::load_credential(model::Credential::ClusterKey);
        const bool valid = !key.empty() && platform::cluster::derive_lmk(key, lmk);
        std::fill(key.begin(), key.end(), '\0');
        if (!valid) {
            wifi_scan_error_ = "Set the C5 shared key first";
            publish_wifi_scan();
            return;
        }
    }
    if (clear_results) {
        wifi_networks_.clear();
        stations_.clear();
    }
    wifi_scan_error_.clear();
    {
        std::lock_guard<std::mutex> lock(wardrive_plan_mutex_);
        wardrive_radio_assignments_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(cluster_mutex_);
        cluster_nodes_.clear();
        incoming_cluster_records_.clear();
        cluster_completions_.clear();
        cluster_link_name_.clear();
        cluster_link_mac_.clear();
        cluster_link_error_.clear();
    }
    cluster_link_active_ = false;
    wardrive_assignment_index_ = 0;
    wardrive_assignment_channel_page_ = 0;
    wifi_list_builder_ = true;
    wifi_capture_stop_ = false;
    wifi_capture_failed_ = false;
    wifi_scan_running_ = true;
    const auto adapters = adapters_;
    const auto selected = model_.selected_adapter_id();
    std::unordered_map<std::string, platform::MonitorSession*> active_sessions;
    for (const auto& id : model_.monitor_preferences())
        active_sessions.emplace(id, &monitor_session_for(id));
    for (const auto& id : active_monitor_ids_)
        active_sessions.emplace(id, &monitor_session_for(id));
    const auto all_idle = model_.wardrive_all_idle_adapters();
    const auto dwell = model_.wardrive_dwell_ms();
    const auto smart_weighting = model_.wardrive_smart_weighting();
    const auto priority = model_.wardrive_priority();
    const auto link_id = model_.wardrive_link_id();
    const bool fast_legacy_ack = std::none_of(model_.geofences().begin(),
        model_.geofences().end(), [](const auto& fence) { return fence.enabled; });
    const auto packet_number_path = model::cluster_packet_number_path();
    std::vector<platform::cluster::DurableReceipt> restored_receipts;
    if (mode != model::WardriveMode::Local && !cluster_receipts_.open(restored_receipts))
        gps_tool_message_ = "Cluster receipt storage unavailable";
    // Pager's legacy record ACK window is only 150 ms. Drain the UI-owned GPS
    // log queue sooner while a Core link is possible.
    if (wifi_scan_timer_ && mode != model::WardriveMode::Local)
        lv_timer_set_period(wifi_scan_timer_, 40);
    try {
        wifi_scan_thread_ = std::thread([this, adapters, selected, active_sessions,
                                         all_idle, dwell, priority, smart_weighting, mode, link_id,
                                         encrypt_c5, fast_legacy_ack, lmk, packet_number_path,
                                         restored_receipts = std::move(restored_receipts)] {
            run_wardrive_capture(adapters, selected, active_sessions, all_idle, dwell,
                                 priority, smart_weighting, mode, link_id, encrypt_c5, fast_legacy_ack, lmk,
                                 packet_number_path, restored_receipts);
        });
    } catch (const std::system_error&) {
        wifi_scan_running_ = false;
        wifi_scan_error_ = "Unable to start wardrive capture";
    }
    publish_wifi_scan();
}

void BaseViewModel::run_wardrive_capture(std::vector<platform::wireless::AdapterInfo> adapters,
                                          std::string selected_id,
                                          std::unordered_map<std::string, platform::MonitorSession*> active_sessions,
                                          bool all_idle, unsigned dwell_ms, unsigned priority, bool smart_weighting,
                                          model::WardriveMode mode, std::string link_id,
                                          bool encrypt_c5, bool fast_legacy_ack,
                                          platform::cluster::Lmk lmk,
                                          std::string packet_number_path,
                                          std::vector<platform::cluster::DurableReceipt> restored_receipts) {
#if defined(__linux__) && !USE_DESKTOP
    using Clock = std::chrono::steady_clock;
    struct Radio {
        std::string id;
        std::string interface_name;
        std::string product;
        std::unique_ptr<platform::MonitorSession> lease;
        platform::MonitorSession* session{};
        int capture{-1};
        std::vector<unsigned> supported;
        std::vector<unsigned> channels;
        std::size_t next_channel{};
        Clock::time_point next_tune{};
        platform::wireless::WardriveSmartDwell smart_dwell;
    };
    std::stable_sort(adapters.begin(), adapters.end(), [&](const auto& a, const auto& b) {
        return a.stable_id == selected_id && b.stable_id != selected_id;
    });
    std::vector<Radio> radios;
    std::set<std::string> phys;
    Radio link;
    std::unique_ptr<platform::cluster::Core> core;
    platform::cluster::PacketNumbers packet_numbers(packet_number_path);
    uint64_t reserved_pn{};
    if (mode != model::WardriveMode::Local) {
        for (const auto& adapter : adapters) {
            if (wifi_capture_stop_) break;
            if (!link_id.empty() && adapter.stable_id != link_id) continue;
            if (adapter.monitor_mode != platform::wireless::CapabilityState::Supported ||
                std::find(adapter.frequencies.begin(), adapter.frequencies.end(),
                          platform::cluster::ControlFrequencyMHz) == adapter.frequencies.end()) continue;
            const auto use = platform::wireless::connection_use(adapter.interface_name);
            if (use == platform::wireless::ConnectionUse::Connected ||
                use == platform::wireless::ConnectionUse::Hotspot) continue;
            link.id = adapter.stable_id;
            link.interface_name = adapter.interface_name;
            link.product = adapter.display_name() == adapter.interface_name ? "" : adapter.display_name();
            if (const auto active = active_sessions.find(adapter.stable_id); active != active_sessions.end())
                link.session = active->second;
            else {
                link.lease = std::make_unique<platform::MonitorSession>();
                if (link.lease->start(monitor_identity(adapter, adapter.monitor_status == "On")) !=
                    "Monitor on") continue;
                link.session = link.lease.get();
            }
            link.capture = link.session->capture_socket();
            if (link.capture < 0 && !link.lease) {
                link.lease = std::make_unique<platform::MonitorSession>();
                if (link.lease->start(monitor_identity(adapter, adapter.monitor_status == "On")) ==
                    "Monitor on") {
                    link.session = link.lease.get();
                    link.capture = link.session->capture_socket();
                }
            }
            if (link.capture < 0 || link.session->tune(platform::cluster::ControlFrequencyMHz) != "OK") {
                if (link.capture >= 0) close(link.capture);
                link.capture = -1;
                continue;
            }
            std::string live_mac;
            std::ifstream("/sys/class/net/" + adapter.interface_name + "/address") >> live_mac;
            platform::cluster::Mac mac{};
            if (!platform::cluster::parse_mac(live_mac, mac)) {
                close(link.capture);
                link.capture = -1;
                continue;
            }
            std::random_device entropy;
            const auto session = (uint64_t(entropy()) << 32) | entropy();
            if (encrypt_c5 && !(reserved_pn = packet_numbers.next())) {
                close(link.capture);
                link.capture = -1;
                std::lock_guard<std::mutex> lock(cluster_mutex_);
                cluster_link_error_ = "Cannot reserve encrypted frame numbers";
                break;
            }
            core = std::make_unique<platform::cluster::Core>(mac, session, encrypt_c5);
            core->restore_receipts(restored_receipts);
            phys.insert(adapter.phy_name.empty() ? adapter.interface_name : adapter.phy_name);
            cluster_link_active_ = true;
            {
                std::lock_guard<std::mutex> lock(cluster_mutex_);
                cluster_link_name_ = link.interface_name;
                cluster_link_mac_ = platform::cluster::mac_string(mac);
            }
            break;
        }
        if (!core) {
            std::lock_guard<std::mutex> lock(cluster_mutex_);
            if (cluster_link_error_.empty())
                cluster_link_error_ = "Core link unavailable; channel 6 radio needed";
        }
    }
    if (mode == model::WardriveMode::Cluster && !core) {
        if (!wifi_capture_stop_) wifi_capture_failed_ = true;
        return;
    }
    const bool weight_local_radios = smart_weighting && !core;
    for (const auto& adapter : adapters) {
        if (wifi_capture_stop_) break;
        if (mode == model::WardriveMode::Cluster || adapter.stable_id == link.id) continue;
        if (!all_idle && adapter.stable_id != selected_id) continue;
        if (adapter.monitor_mode != platform::wireless::CapabilityState::Supported ||
            adapter.frequencies.empty()) continue;
        const auto use = platform::wireless::connection_use(adapter.interface_name);
        if (use == platform::wireless::ConnectionUse::Connected ||
            use == platform::wireless::ConnectionUse::Hotspot) continue;
        const auto phy = adapter.phy_name.empty() ? adapter.interface_name : adapter.phy_name;
        if (phys.count(phy)) continue;
        Radio radio;
        radio.id = adapter.stable_id;
        radio.interface_name = adapter.interface_name;
        radio.product = adapter.display_name() == adapter.interface_name ? "" : adapter.display_name();
        if (const auto active = active_sessions.find(adapter.stable_id); active != active_sessions.end())
            radio.session = active->second;
        else {
            radio.lease = std::make_unique<platform::MonitorSession>();
            auto identity = monitor_identity(adapter, adapter.monitor_status == "On");
            if (radio.lease->start(identity) != "Monitor on") continue;
            radio.session = radio.lease.get();
        }
        radio.capture = radio.session->capture_socket();
        if (radio.capture < 0 && !radio.lease) {
            radio.lease = std::make_unique<platform::MonitorSession>();
            auto identity = monitor_identity(adapter, adapter.monitor_status == "On");
            if (radio.lease->start(identity) == "Monitor on") {
                radio.session = radio.lease.get();
                radio.capture = radio.session->capture_socket();
            }
        }
        if (radio.capture < 0) continue;
        phys.insert(phy);
        radio.supported = adapter.frequencies;
        radios.push_back(std::move(radio));
    }
    if (radios.empty() && !core) {
        if (!wifi_capture_stop_) wifi_capture_failed_ = true;
        return;
    }
    const auto rebuild_plan = [&] {
        std::vector<platform::wireless::WardriveRadioPlan> requested;
        for (const auto& radio : radios)
            if (radio.capture >= 0) requested.push_back({radio.id, radio.supported, {}});
        const auto plans = platform::wireless::wardrive_channel_blocks(std::move(requested), priority);
        std::size_t index = 0;
        for (auto& radio : radios) {
            radio.channels = radio.capture >= 0 ? plans[index++].channels : std::vector<unsigned>{};
            radio.next_channel = 0;
            radio.next_tune = {};
        }
        std::vector<WardriveRadioAssignment> assignments;
        assignments.reserve(plans.size());
        index = 0;
        for (const auto& radio : radios) {
            if (radio.capture < 0) continue;
            assignments.push_back({radio.interface_name, radio.product, plans[index++].channels});
        }
        {
            std::lock_guard<std::mutex> lock(wardrive_plan_mutex_);
            wardrive_radio_assignments_ = std::move(assignments);
        }
        wardrive_active_radios_ = static_cast<unsigned>(plans.size());
    };
    rebuild_plan();
    uint8_t bytes[65535];
    std::mt19937 random{std::random_device{}()};
    uint16_t link_sequence{};
    const auto started = Clock::now();
    auto last_node_refresh = started;
    std::deque<platform::cluster::Outbound> pending_tx;
    std::vector<uint8_t> pending_air;
    while (!wifi_capture_stop_) {
        const auto now = Clock::now();
        if (core && link.capture >= 0) {
            const auto tick = static_cast<uint32_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(now - started).count() + 1);
            core->service(tick);
            std::deque<std::pair<uint64_t, Delivery::Status>> completed;
            {
                std::lock_guard<std::mutex> lock(cluster_mutex_);
                completed.swap(cluster_completions_);
            }
            for (const auto& item : completed) core->complete(item.first, item.second);
            platform::cluster::PendingRecord record;
            while (core->take_record(record)) {
                std::lock_guard<std::mutex> lock(cluster_mutex_);
                if (incoming_cluster_records_.size() < 128)
                    incoming_cluster_records_.push_back(std::move(record));
                else core->complete(record.ticket, Delivery::Status::RejectedFull);
            }
            platform::cluster::Outbound outbound;
            while (core->take_outbound(outbound)) {
                if (pending_tx.size() == 256) {
                    pending_tx.pop_front();
                    pending_air.clear();
                }
                pending_tx.push_back(std::move(outbound));
            }
            for (unsigned attempt = 0; attempt < 16 && !pending_tx.empty(); ++attempt) {
                auto& packet = pending_tx.front();
                if (pending_air.empty()) {
                    if (packet.encrypted) {
                        const auto pn = reserved_pn ? std::exchange(reserved_pn, 0) : packet_numbers.next();
                        if (pn) pending_air = platform::cluster::make_secure_air_frame(
                            core->mac(), packet.destination, packet.payload.data(),
                            packet.payload.size(), link_sequence++, random(), pn, lmk);
                    } else pending_air = platform::cluster::make_air_frame(
                        core->mac(), packet.destination, packet.payload.data(),
                        packet.payload.size(), link_sequence++, random());
                }
                if (pending_air.empty() && !packet.encrypted) { pending_tx.pop_front(); continue; }
                if (pending_air.empty()) {
                    std::lock_guard<std::mutex> lock(cluster_mutex_);
                    cluster_link_error_ = "Encrypted Core transmit unavailable";
                    close(link.capture);
                    link.capture = -1;
                    cluster_link_active_ = false;
                    break;
                }
                const auto sent = send(link.capture, pending_air.data(), pending_air.size(), MSG_DONTWAIT);
                if (sent == static_cast<ssize_t>(pending_air.size())) {
                    pending_tx.pop_front();
                    pending_air.clear();
                }
                else if (sent < 0 && (errno == EAGAIN || errno == ENOBUFS)) break;
                else {
                    std::lock_guard<std::mutex> lock(cluster_mutex_);
                    cluster_link_error_ = "Core link transmit failed";
                    close(link.capture);
                    link.capture = -1;
                    cluster_link_active_ = false;
                    break;
                }
            }
            if (now - last_node_refresh >= std::chrono::milliseconds(500)) {
                last_node_refresh = now;
                std::lock_guard<std::mutex> lock(cluster_mutex_);
                cluster_nodes_ = core->nodes(tick);
            }
        }
        std::vector<pollfd> ready;
        ready.reserve(radios.size() + 1);
        if (link.capture >= 0) ready.push_back({link.capture, POLLIN, 0});
        for (auto& radio : radios) {
            if (radio.capture < 0) continue;
            if (!radio.channels.empty() && now >= radio.next_tune) {
                const auto mhz = radio.channels[radio.next_channel];
                if (radio.session->tune(mhz) == "OK" &&
                    (radio.id == selected_id || radios.size() == 1))
                    wardrive_tuned_frequency_ = mhz;
                radio.next_channel = (radio.next_channel + 1) % radio.channels.size();
                const auto elapsed = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count());
                radio.next_tune = Clock::now() + std::chrono::milliseconds(
                    weight_local_radios ? radio.smart_dwell.dwell_ms(mhz, dwell_ms, elapsed) : dwell_ms);
            }
            ready.push_back({radio.capture, POLLIN, 0});
        }
        if (ready.empty()) break;
        const int status = poll(ready.data(), ready.size(), core ? 25 : 100);
        if (status < 0) { if (errno == EINTR) continue; break; }
        if (status == 0) continue;
        bool lost_radio = false;
        for (auto& item : ready) {
            if (item.fd == link.capture && link.capture >= 0) {
                if (item.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    close(link.capture);
                    link.capture = -1;
                    cluster_link_active_ = false;
                    std::lock_guard<std::mutex> lock(cluster_mutex_);
                    cluster_link_error_ = "Core link radio disconnected";
                } else if (item.revents & POLLIN) {
                    const auto count = read(item.fd, bytes, sizeof(bytes));
                    platform::cluster::AirFrame frame;
                    if (count > 0 && platform::cluster::parse_air_frame(
                            bytes, static_cast<std::size_t>(count), frame,
                            encrypt_c5 ? &lmk : nullptr)) {
                        const auto tick = static_cast<uint32_t>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count() + 1);
                        core->receive(frame, tick, fast_legacy_ack);
                    }
                }
                continue;
            }
            if (item.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                close(item.fd);
                for (auto& radio : radios) if (radio.capture == item.fd) radio.capture = -1;
                lost_radio = true;
                continue;
            }
            if (!(item.revents & POLLIN)) continue;
            const auto count = read(item.fd, bytes, sizeof(bytes));
            if (count <= 0) {
                close(item.fd);
                for (auto& radio : radios) if (radio.capture == item.fd) radio.capture = -1;
                lost_radio = true;
                continue;
            }
            platform::wireless::FrameObservation frame;
            if (!platform::wireless::parse_monitor_frame(bytes, static_cast<std::size_t>(count), frame)) continue;
            if (weight_local_radios && frame.frequency_mhz > 0) {
                const auto elapsed = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count());
                for (auto& radio : radios) if (radio.capture == item.fd) {
                    radio.smart_dwell.observe(static_cast<unsigned>(frame.frequency_mhz), frame.bssid, elapsed);
                    radio.smart_dwell.observe(static_cast<unsigned>(frame.frequency_mhz), frame.client, elapsed);
                    break;
                }
            }
            std::lock_guard<std::mutex> lock(wifi_scan_mutex_);
            if (incoming_frames_.size() < 1024) incoming_frames_.push_back(std::move(frame));
        }
        if (lost_radio) rebuild_plan();
        if (mode == model::WardriveMode::Cluster && link.capture < 0) break;
    }
    for (auto& radio : radios) if (radio.capture >= 0) close(radio.capture);
    if (link.capture >= 0) close(link.capture);
    cluster_link_active_ = false;
    {
        std::lock_guard<std::mutex> lock(wardrive_plan_mutex_);
        wardrive_radio_assignments_.clear();
    }
    wardrive_active_radios_ = 0;
    if (!wifi_capture_stop_) wifi_capture_failed_ = true;
#else
    (void)adapters; (void)selected_id; (void)active_sessions;
    (void)all_idle; (void)dwell_ms; (void)priority; (void)smart_weighting; (void)mode; (void)link_id;
    (void)restored_receipts;
    if (!wifi_capture_stop_) wifi_capture_failed_ = true;
#endif
}

void BaseViewModel::start_wifi_scan(bool clear_results) {
    if (wardrive_session_) {
        wifi_scan_error_ = wardrive_wifi_warning();
        if (!wifi_scan_error_.empty()) { publish_wifi_scan(); return; }
        start_wardrive_capture(clear_results);
        return;
    }
    stop_wifi_capture();
    if (remote_session_) { remote_view_ = 0; remote_detail_tab_ = 0; }
    const auto recovered = reconcile_selected_monitor();
    if (!recovered.empty()) { wifi_scan_error_ = recovered; publish_wifi_scan(); return; }
    apply_pending_monitor_reconcile();
    const auto selected = std::find_if(adapters_.begin(), adapters_.end(), [&](const auto& adapter) {
        return adapter.stable_id == model_.selected_adapter_id();
    });
    if (selected == adapters_.end()) {
        wifi_scan_error_ = "Select an adapter on the Adapters page";
        publish_wifi_scan();
        return;
    }
    const bool same_interface = wifi_scan_interface_ == selected->interface_name;
    wifi_scan_interface_ = selected->interface_name;
    wifi_frequencies_ = selected->frequencies;
    std::stable_sort(wifi_frequencies_.begin(), wifi_frequencies_.end(), [](unsigned a, unsigned b) {
        return (a < 3000) != (b < 3000) ? a < 3000 : a < b;
    });
    wifi_frequencies_.erase(std::unique(wifi_frequencies_.begin(), wifi_frequencies_.end()), wifi_frequencies_.end());
    wifi_scan_error_ = collection_warning(model::RadioRequirement::Monitor);
    if (!wifi_scan_error_.empty()) { publish_wifi_scan(); return; }
    remote_scan_frequencies_ = remote_session_ ?
        platform::remote_id::scan_frequencies(wifi_frequencies_) : std::vector<unsigned>{};
    if (remote_session_ && remote_scan_frequencies_.empty()) {
        wifi_scan_error_ = "Adapter has no Remote ID channel 6 or 149";
        publish_wifi_scan();
        return;
    }
    const auto acquired = acquire_monitor_capture();
    const int capture = acquired.fd;
    if (capture < 0) {
        wifi_scan_error_ = acquired.error.empty() ? "Monitor capture unavailable" : acquired.error;
        publish_wifi_scan();
        return;
    }
    // A new capture session must not discard APs and clients built on this adapter.
    // D/Restart explicitly starts a fresh inventory; changing adapters does too.
    if (clear_results || !same_interface) {
        wifi_networks_.clear();
        stations_.clear();
        probe_requests_.clear();
        pineapple_items_.clear();
        pineapple_tracker_.clear();
        if (!same_interface) pwnagotchi_items_.clear();
        csa_selected_.clear();
        csa_plan_ = {};
        csa_cursor_ = 0;
        if (csa_entry_) csa_message_ = "Listening for access points...";
    }
    wifi_scan_detail_index_ = 0;
    wifi_client_index_ = 0;
    station_cursor_ = 0;
    probe_request_cursor_ = 0;
    pineapple_cursor_ = 0;
    pineapple_action_cursor_ = 0;
    station_global_action_ = false;
    station_inventory_entry_ = false;
    wifi_view_ = raw_session_ ? 7 : pineapple_session_ ? 11 : csa_entry_ ? 19 : deauth_entry_ ? 16 : 0;
    wifi_scan_details_expanded_ = raw_session_ || pineapple_session_ || deauth_entry_ || csa_entry_;
    wifi_list_builder_ = !raw_session_ && !remote_session_ && !pineapple_session_ &&
                         !channel_session_ && !pwnagotchi_session_;
    wifi_info_tab_ = 0;
    wifi_feed_frames_.clear();
    raw_feed_frames_.clear();
    wifi_feed_target_.clear();
    wifi_feed_frequency_ = 0;
    wifi_feed_count_ = 0;
    raw_feed_offset_ = 0;
    raw_frames_seen_ = 0;
    raw_displayed_count_ = 0;
    raw_filter_mask_ = 0;
    raw_filter_cursor_ = 0;
    wifi_capture_stop_ = false;
    wifi_capture_failed_ = false;
    wifi_hop_index_ = 0;
    remote_hop_index_ = 0;
    raw_channel_index_ = 0;
    wifi_tuned_frequency_ = 0;
    wifi_tune_failed_frequency_ = 0;
    wifi_hop_tick_ = 0;
    wifi_scan_running_ = true;
    if (channel_session_ && channel_activity_.snapshot(lv_tick_get()).empty())
        channel_activity_.reset(wifi_frequencies_);
    try {
        wifi_scan_thread_ = std::thread([this, capture, raw_mode = raw_session_,
                                         remote_mode = remote_session_, pineapple_mode = pineapple_session_,
                                         pwnagotchi_mode = pwnagotchi_session_,
                                         channel_mode = channel_session_] {
#if defined(__linux__) && !USE_DESKTOP
            uint8_t bytes[65535];
            while (!wifi_capture_stop_) {
                pollfd ready{capture, POLLIN, 0};
                const int status = poll(&ready, 1, 150);
                if (status < 0) { if (errno == EINTR) continue; break; }
                if (status == 0) continue;
                if (ready.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
                if (!(ready.revents & POLLIN)) continue;
                const auto count = read(capture, bytes, sizeof(bytes));
                if (count <= 0) break;
                if (remote_mode) {
                    platform::remote_id::Packet packet;
                    if (platform::remote_id::decode_monitor_frame(bytes, static_cast<size_t>(count), packet)) {
                        std::lock_guard<std::mutex> lock(wifi_scan_mutex_);
                        if (incoming_remote_.size() < 128) incoming_remote_.push_back(std::move(packet));
                    }
                    continue;
                }
                if (channel_mode) {
                    platform::wireless::FrameSummary frame;
                    std::size_t header{};
                    int frequency{}, rssi{};
                    bool has_rssi{};
                    const bool parsed = platform::wireless::parse_frame_summary(bytes, static_cast<size_t>(count), frame);
                    if (!parsed && !platform::wireless::monitor_header(bytes, static_cast<size_t>(count),
                                                                        header, frequency, rssi, has_rssi)) continue;
                    const auto mhz = parsed ? frame.frequency_mhz : frequency;
                    if (mhz <= 0) continue;
                    std::lock_guard<std::mutex> lock(wifi_scan_mutex_);
                    auto& item = incoming_channel_counts_[static_cast<unsigned>(mhz)];
                    ++item.frames;
                    if (parsed && frame.kind == platform::wireless::FrameKind::Beacon) ++item.beacons;
                    else if (parsed && frame.kind == platform::wireless::FrameKind::Probe) ++item.probes;
                    else if (parsed && frame.kind == platform::wireless::FrameKind::Data) ++item.data;
                    continue;
                }
                if (raw_mode) ++raw_frames_seen_;
                platform::wireless::FrameObservation observation;
                platform::wireless::FrameSummary summary;
                const bool has_summary = platform::wireless::parse_frame_summary(bytes, static_cast<size_t>(count), summary);
                platform::remote_id::Packet remote_packet;
                const bool has_remote = raw_mode && has_summary &&
                    summary.kind == platform::wireless::FrameKind::RemoteId &&
                    platform::remote_id::decode_monitor_frame(bytes, static_cast<size_t>(count), remote_packet);
                platform::wireless::PineappleObservation pineapple;
                // Feed every raw beacon through the behavior tracker so candidates that
                // emerge only after several distinct SSIDs are retained too.
                const bool has_pineapple = (pineapple_mode || raw_mode) &&
                    platform::wireless::inspect_pineapple_beacon(bytes, static_cast<size_t>(count), pineapple);
                platform::wireless::ProbeRequestObservation probe_request;
                const bool has_probe_request = wifi_list_builder_ &&
                    platform::wireless::parse_probe_request(bytes, static_cast<size_t>(count), probe_request);
                const bool has_observation = wifi_list_builder_ &&
                    platform::wireless::parse_monitor_frame(bytes, static_cast<size_t>(count), observation);
                platform::wireless::PwnagotchiObservation pwnagotchi;
                const bool has_pwnagotchi = pwnagotchi_mode &&
                    platform::wireless::parse_pwnagotchi_beacon(bytes, static_cast<size_t>(count), pwnagotchi);
                if (raw_mode && !has_summary) summary.type = "Unparsed";
                if (!raw_mode && !has_summary && !has_observation && !has_pineapple &&
                    !has_probe_request && !has_pwnagotchi) continue;
                std::lock_guard<std::mutex> lock(wifi_scan_mutex_);
                if (has_observation && wifi_list_builder_ && incoming_frames_.size() < 1024)
                    incoming_frames_.push_back(std::move(observation));
                if ((has_summary || raw_mode) && incoming_summaries_.size() < 1024) incoming_summaries_.push_back(std::move(summary));
                if (has_remote && incoming_remote_.size() < 128) incoming_remote_.push_back(std::move(remote_packet));
                if (has_pineapple && incoming_pineapple_.size() < 256)
                    incoming_pineapple_.push_back(std::move(pineapple));
                if (has_probe_request && wifi_list_builder_ && incoming_probe_requests_.size() < 1024)
                    incoming_probe_requests_.push_back(std::move(probe_request));
                if (has_pwnagotchi && incoming_pwnagotchi_.size() < 128)
                    incoming_pwnagotchi_.push_back(std::move(pwnagotchi));
            }
            if (!wifi_capture_stop_) wifi_capture_failed_ = true;
            close(capture);
#endif
        });
        wifi_scan_error_.clear();
    } catch (const std::system_error&) {
#if defined(__linux__) && !USE_DESKTOP
        close(capture);
#endif
        wifi_scan_running_ = false;
        wifi_scan_error_ = "Unable to start frame capture";
    }
    publish_wifi_scan();
}

void BaseViewModel::restart_wifi_scan() {
    if (pineapple_session_ && wifi_view_ == 11) {
        pineapple_items_.clear();
        pineapple_tracker_.clear();
        pineapple_cursor_ = 0;
        start_wifi_scan(false);
        return;
    }
    const bool station_list = wifi_view_ == 8 && station_inventory_entry_;
    const bool probe_list = wifi_view_ == 21;
    start_wifi_scan(true);
    if (station_list || probe_list) {
        station_inventory_entry_ = station_list;
        wifi_view_ = station_list ? 8 : 21;
        wifi_scan_details_expanded_ = true;
        publish_wifi_scan();
    }
}

void BaseViewModel::stop_wifi_capture() {
    wifi_capture_stop_ = true;
    if (wifi_scan_thread_.joinable()) wifi_scan_thread_.join();
    if (wifi_scan_timer_) lv_timer_set_period(wifi_scan_timer_, 100);
    if (wifi_hop_job_.valid()) {
        wifi_hop_job_.wait();
        wifi_hop_job_ = {}; // A later scan must not consume this session's tune result.
    }
    wifi_scan_running_ = false;
    wardrive_active_radios_ = 0;
    wardrive_tuned_frequency_ = 0;
    // Drain the final producer batch before presenting any retained inventory.
    // This preserves APs, stations, probe requests, Remote ID, and Pineapple clues
    // captured between the last UI timer tick and thread shutdown.
    finish_wifi_scan_if_ready();
    if (channel_session_) channel_activity_.tuned(0, lv_tick_get());
    fox_hunt_.reset();
    fox_target_ = FoxTarget::None;
}

void BaseViewModel::advance_wifi_channel() {
    if (wardrive_session_) return;
    if (!wifi_scan_running_ || wifi_frequencies_.empty()) return;
    if (wifi_hop_job_.valid()) {
        if (wifi_hop_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const auto reply = wifi_hop_job_.get();
        if (reply == "OK") {
            wifi_tuned_frequency_ = wifi_frequencies_[wifi_hop_index_];
            if (channel_session_) channel_activity_.tuned(wifi_tuned_frequency_, lv_tick_get());
            wifi_tune_failed_frequency_ = 0;
            wifi_scan_error_.clear();
        }
        else { wifi_tune_failed_frequency_ = wifi_frequencies_[wifi_hop_index_]; wifi_scan_error_ = "Channel tune failed"; }
        if (remote_session_) wifi_hop_tick_ = lv_tick_get();
        publish_wifi_scan();
    }
    const auto& recording = pcap_capture_.filter();
    const bool pinned = pcap_capture_.active() && recording.scope != platform::pcap::Scope::All;
    const bool raw_browsing = raw_session_ && (wifi_view_ == 0 || wifi_view_ == 7 ||
                                                 wifi_view_ == 8 || wifi_view_ == 9);
    const bool hopping = wardrive_session_ || channel_session_ ||
                         (pwnagotchi_session_ && pwnagotchi_view_ != 3) ||
                         (remote_session_ && remote_view_ != 3) ||
                         (!raw_session_ && !pineapple_session_ && !channel_session_ &&
                          !pwnagotchi_session_ && (wifi_view_ == 0 || wifi_view_ == 16 || wifi_view_ == 19 || wifi_view_ == 21 ||
                            (wifi_view_ == 8 && station_inventory_entry_))) ||
                         (pineapple_session_ && wifi_view_ == 11) ||
                         (raw_browsing && raw_auto_hop_);
    const bool remote_hopping = remote_session_ && remote_view_ != 3;
    const unsigned dwell = remote_hopping && !remote_scan_frequencies_.empty() ?
        platform::remote_id::dwell_ms(remote_scan_frequencies_[remote_hop_index_]) : 650u;
    if (!pinned && wifi_hop_tick_ && lv_tick_elaps(wifi_hop_tick_) < dwell && hopping) return;
    unsigned requested{};
    if (pinned) {
        requested = static_cast<unsigned>(recording.frequency_mhz);
    } else if (remote_hopping && !remote_scan_frequencies_.empty()) {
        remote_hop_index_ = wifi_hop_tick_ ?
            (remote_hop_index_ + 1) % remote_scan_frequencies_.size() : 0;
        requested = remote_scan_frequencies_[remote_hop_index_];
    } else if (hopping) {
        wifi_hop_index_ = wifi_hop_tick_ ? (wifi_hop_index_ + 1) % wifi_frequencies_.size() : 0;
        requested = wifi_frequencies_[wifi_hop_index_];
    } else if (remote_session_ && remote_view_ == 3) {
        requested = fox_hunt_.frequency_mhz();
    } else if (pwnagotchi_session_ && pwnagotchi_view_ == 3) {
        requested = pwnagotchi_fox_.frequency_mhz();
    } else if (station_global_action_ && wifi_view_ == 10) {
        requested = fox_hunt_.frequency_mhz();
    } else if (station_global_action_ && wifi_view_ == 6) {
        requested = static_cast<unsigned>(wifi_feed_frequency_);
    } else if (station_global_action_ && station_cursor_ < stations_.size()) {
        requested = static_cast<unsigned>(stations_[station_cursor_].frequency_mhz);
    } else if (pineapple_session_ && pineapple_cursor_ < pineapple_items_.size()) {
        requested = static_cast<unsigned>(pineapple_items_[pineapple_cursor_].frequency_mhz);
    } else if (raw_browsing) {
        requested = wifi_frequencies_[raw_channel_index_];
    } else if (wifi_scan_detail_index_ < wifi_networks_.size()) {
        requested = wifi_networks_[wifi_scan_detail_index_].frequency_mhz;
    }
    if (!requested) return;
    const auto found = std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), requested);
    if (found == wifi_frequencies_.end()) return;
    wifi_hop_index_ = static_cast<size_t>(found - wifi_frequencies_.begin());
    if (requested == wifi_tuned_frequency_) {
        if (remote_hopping) wifi_hop_tick_ = lv_tick_get();
        return;
    }
    if (requested == wifi_tune_failed_frequency_ && !remote_session_) return;
    wifi_hop_tick_ = lv_tick_get();
    auto* session = &monitor_session_for(model_.selected_adapter_id());
    wifi_hop_job_ = std::async(std::launch::async, [session, requested] { return session->tune(requested); });
}

void BaseViewModel::previous_wifi_scan_page() {
    if (wifi_view_ == 0) {
        const auto visible = wifi_visible_indices();
        if (!visible.empty()) {
            const auto cursor = wifi_visible_cursor(visible);
            wifi_scan_detail_index_ = visible[(cursor + visible.size() - 1) % visible.size()];
        }
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 21) { if (probe_request_cursor_) --probe_request_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 19) { if (csa_cursor_) --csa_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 20) { if (csa_cursor_) --csa_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 17) { if (deauth_target_cursor_) --deauth_target_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 18) return;
    if (wifi_view_ == 24) { if (handshake_cursor_) --handshake_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 25) { request_handshake_switch(-1); return; }
    if (wifi_view_ == 11) { if (pineapple_cursor_) --pineapple_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 12) { if (pineapple_action_cursor_) --pineapple_action_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 15) { if (wifi_feed_offset_ + 1 < wifi_feed_frames_.size()) ++wifi_feed_offset_; publish_wifi_scan(); return; }
    if (wifi_view_ == 13 || wifi_view_ == 14) return;
    if (wifi_view_ == 10) return;
    if (wifi_view_ == 9) { if (raw_filter_cursor_) --raw_filter_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 8) {
        if (!stations_.empty()) station_cursor_ = (station_cursor_ + stations_.size() - 1) % stations_.size();
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 22) { wifi_operation_index_ = (wifi_operation_index_ + 2) % 3; publish_wifi_scan(); return; }
    if (wifi_view_ == 23) return;
    if (wifi_view_ == 7) { if (raw_feed_offset_ + 1 < raw_feed_frames_.size()) ++raw_feed_offset_; publish_wifi_scan(); return; }
    if (wifi_view_ == 6) { if (wifi_feed_offset_ + 1 < wifi_feed_frames_.size()) ++wifi_feed_offset_; publish_wifi_scan(); return; }
    if (wifi_view_ == 4 || wifi_view_ == 5) { if (wifi_operation_index_) --wifi_operation_index_; publish_wifi_scan(); return; }
    auto& index = wifi_view_ == 2 || wifi_view_ == 3 ? wifi_client_index_ : wifi_scan_detail_index_;
    if (index > 0) { --index; if (wifi_view_ <= 1) wifi_info_tab_ = 0; }
    publish_wifi_scan();
}

void BaseViewModel::next_wifi_scan_page() {
    if (wifi_view_ == 0) {
        const auto visible = wifi_visible_indices();
        if (!visible.empty()) {
            const auto cursor = wifi_visible_cursor(visible);
            wifi_scan_detail_index_ = visible[(cursor + 1) % visible.size()];
        }
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 21) {
        if (probe_request_cursor_ + 1 < probe_requests_.size()) ++probe_request_cursor_;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 19) {
        const auto count = wifi_networks_.size() + 2;
        if (csa_cursor_ + 1 < count) ++csa_cursor_;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 20) {
        if (csa_cursor_ + 1 < csa_plan_.targets.size()) ++csa_cursor_;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 17) {
        const auto count = deauth_station_macs_.size() + 3;
        if (deauth_target_cursor_ + 1 < count) ++deauth_target_cursor_;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 18) return;
    if (wifi_view_ == 24) {
        if (handshake_cursor_ + 1 < handshake_targets_.size() + 2) ++handshake_cursor_;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 25) { request_handshake_switch(1); return; }
    if (wifi_view_ == 11) { if (pineapple_cursor_ + 1 < pineapple_items_.size()) ++pineapple_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 12) { if (pineapple_action_cursor_ < 3) ++pineapple_action_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 15) { if (wifi_feed_offset_) --wifi_feed_offset_; publish_wifi_scan(); return; }
    if (wifi_view_ == 13 || wifi_view_ == 14) return;
    if (wifi_view_ == 10) return;
    if (wifi_view_ == 9) { if (raw_filter_cursor_ < static_cast<size_t>(platform::wireless::FrameKind::Count)) ++raw_filter_cursor_; publish_wifi_scan(); return; }
    if (wifi_view_ == 8) {
        if (!stations_.empty()) station_cursor_ = (station_cursor_ + 1) % stations_.size();
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 22) { wifi_operation_index_ = (wifi_operation_index_ + 1) % 3; publish_wifi_scan(); return; }
    if (wifi_view_ == 23) return;
    if (wifi_view_ == 7) { if (raw_feed_offset_) --raw_feed_offset_; publish_wifi_scan(); return; }
    if (wifi_view_ == 6) { if (wifi_feed_offset_) --wifi_feed_offset_; publish_wifi_scan(); return; }
    if (wifi_view_ == 4 || wifi_view_ == 5) {
        if (wifi_operation_index_ + 1 < (wifi_view_ == 4 ? static_cast<std::size_t>(ApOperation::Count) : 5u)) ++wifi_operation_index_;
        publish_wifi_scan(); return;
    }
    auto& index = wifi_view_ == 2 || wifi_view_ == 3 ? wifi_client_index_ : wifi_scan_detail_index_;
    const auto limit = (wifi_view_ == 2 || wifi_view_ == 3) && wifi_scan_detail_index_ < wifi_networks_.size() ?
        wifi_networks_[wifi_scan_detail_index_].clients.size() : wifi_networks_.size();
    if (index + 1 < limit) { ++index; if (wifi_view_ <= 1) wifi_info_tab_ = 0; }
    publish_wifi_scan();
}

bool BaseViewModel::resume_wifi_capture_for_target(int return_view) {
    if (wifi_scan_running_) return true;
    const auto detail = wifi_scan_detail_index_;
    const auto client = wifi_client_index_;
    const auto operation = wifi_operation_index_;
    const auto pineapple = pineapple_cursor_;
    const auto pineapple_action = pineapple_action_cursor_;
    const bool global_station = station_global_action_;
    const auto station = station_cursor_;
    const bool station_entry = station_inventory_entry_;
    start_wifi_scan(false);
    if (return_view == 22 && station >= stations_.size()) {
        wifi_scan_error_ = "Station inventory changed";
        wifi_view_ = 8;
        return false;
    }
    if ((return_view == 4 || return_view == 5) && detail >= wifi_networks_.size()) {
        wifi_scan_error_ = "Target inventory changed";
        wifi_view_ = 0; wifi_scan_details_expanded_ = false;
        return false;
    }
    if (return_view == 5 && client >= wifi_networks_[detail].clients.size()) {
        wifi_scan_error_ = "Station inventory changed";
        wifi_view_ = 0; wifi_scan_details_expanded_ = false;
        return false;
    }
    if (return_view == 12 && pineapple >= pineapple_items_.size()) {
        wifi_scan_error_ = "Candidate inventory changed";
        wifi_view_ = 11; wifi_scan_details_expanded_ = true;
        return false;
    }
    wifi_scan_detail_index_ = detail;
    wifi_client_index_ = client;
    wifi_operation_index_ = operation;
    pineapple_cursor_ = pineapple;
    pineapple_action_cursor_ = pineapple_action;
    station_global_action_ = global_station;
    station_cursor_ = station;
    station_inventory_entry_ = station_entry;
    wifi_view_ = return_view;
    wifi_scan_details_expanded_ = true;
    return wifi_scan_running_;
}

void BaseViewModel::toggle_wifi_scan_details() {
    if (wifi_view_ == 21) {
        if (probe_request_cursor_ >= probe_requests_.size()) return;
        const auto& request = probe_requests_[probe_request_cursor_];
        if (request.wildcard || request.raw_ssid.empty() || request.raw_ssid.size() > 32) {
            wifi_scan_error_ = "Select a named probe request (1 to 32 bytes)";
            publish_wifi_scan();
            return;
        }
        show_karma_probe_target(probe_request_cursor_);
        return;
    }
    if (wifi_view_ == 19) {
        if (csa_selected_.size() < wifi_networks_.size()) csa_selected_.resize(wifi_networks_.size(), false);
        if (csa_cursor_ == 0) prepare_csa(false);
        else if (csa_cursor_ == 1) prepare_csa(true);
        else {
            const auto index = csa_cursor_ - 2;
            if (index < csa_selected_.size()) csa_selected_[index] = !csa_selected_[index];
        }
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 20) { execute_csa(); return; }
    if (wifi_view_ == 16) { if (!wifi_networks_.empty()) open_deauth_targets(); publish_wifi_scan(); return; }
    if (wifi_view_ == 17) {
        if (wifi_scan_detail_index_ >= wifi_networks_.size()) return;
        const auto clients = deauth_station_macs_.size();
        if (deauth_target_cursor_ < clients) {
            if (deauth_target_cursor_ < deauth_selected_.size()) deauth_selected_[deauth_target_cursor_] = !deauth_selected_[deauth_target_cursor_];
        } else if (deauth_target_cursor_ == clients) prepare_deauth(platform::wireless::DeauthScope::SelectedStations);
        else if (deauth_target_cursor_ == clients + 1) prepare_deauth(platform::wireless::DeauthScope::AllStations);
        else prepare_deauth(platform::wireless::DeauthScope::Broadcast);
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 18) { execute_deauth(); return; }
    if (wifi_view_ == 24) {
        if (handshake_cursor_ < handshake_targets_.size())
            handshake_selected_[handshake_cursor_] = !handshake_selected_[handshake_cursor_];
        else prepare_handshake(handshake_cursor_ == handshake_targets_.size() + 1);
        if (wifi_view_ == 24) publish_wifi_scan();
        return;
    }
    if (wifi_view_ == 25) { execute_handshake(); return; }
    if (wifi_view_ == 11) {
        if (pineapple_cursor_ < pineapple_items_.size()) { wifi_view_ = 12; pineapple_action_cursor_ = 0; }
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 12) {
        if (pineapple_cursor_ >= pineapple_items_.size()) return;
        if ((pineapple_action_cursor_ == 1 || pineapple_action_cursor_ == 2) &&
            !resume_wifi_capture_for_target(12)) { publish_wifi_scan(); return; }
        const auto& item = pineapple_items_[pineapple_cursor_];
        if (pineapple_action_cursor_ == 0) wifi_view_ = 13;
        else if (pineapple_action_cursor_ == 1) {
            const auto mhz = static_cast<unsigned>(item.frequency_mhz);
            if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), mhz) == wifi_frequencies_.end())
                wifi_scan_error_ = "Candidate channel unavailable";
            else if (pcap_pinned_frequency() && pcap_pinned_frequency() != mhz)
                wifi_scan_error_ = "Stop target PCAP to change channel";
            else {
                wifi_scan_error_.clear(); wifi_feed_target_ = item.mac;
                wifi_feed_frames_.clear(); wifi_feed_count_ = 0; wifi_feed_offset_ = 0;
                wifi_view_ = 15;
            }
        } else if (pineapple_action_cursor_ == 2) begin_pineapple_fox_hunt();
        wifi_hop_tick_ = 0; wifi_tune_failed_frequency_ = 0;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 13 || wifi_view_ == 14 || wifi_view_ == 15) return;
    if (wifi_view_ == 9) {
        const auto bit = raw_filter_cursor_ ? platform::wireless::frame_kind_bit(
            static_cast<platform::wireless::FrameKind>(raw_filter_cursor_ - 1)) : 0u;
        raw_filter_mask_ = bit ? raw_filter_mask_ ^ bit : 0u;
        raw_feed_frames_.clear(); raw_feed_offset_ = 0; raw_displayed_count_ = 0;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 7) { wifi_view_ = 0; wifi_scan_details_expanded_ = true; publish_wifi_scan(); return; }
    if (wifi_view_ == 10) return;
    if (wifi_view_ == 8) {
        if (station_cursor_ >= stations_.size()) return;
        station_global_action_ = true;
        wifi_view_ = 22; wifi_operation_index_ = 0;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 22) {
        if (station_cursor_ >= stations_.size()) return;
        if (wifi_operation_index_ == 0) wifi_view_ = 23;
        else if (wifi_operation_index_ == 1) {
            if (!resume_wifi_capture_for_target(22)) { publish_wifi_scan(); return; }
            const auto& station = stations_[station_cursor_];
            const auto mhz = static_cast<unsigned>(station.frequency_mhz);
            if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), mhz) == wifi_frequencies_.end())
                wifi_scan_error_ = "Station channel unavailable";
            else if (pcap_pinned_frequency() && pcap_pinned_frequency() != mhz)
                wifi_scan_error_ = "Stop target PCAP to change channel";
            else {
                wifi_scan_error_.clear(); wifi_feed_target_ = station.mac;
                wifi_feed_frequency_ = station.frequency_mhz; wifi_feed_station_ = true;
                wifi_feed_frames_.clear(); wifi_feed_count_ = 0; wifi_feed_offset_ = 0;
                wifi_view_ = 6;
            }
        } else if (wifi_operation_index_ == 2) {
            if (!resume_wifi_capture_for_target(22)) { publish_wifi_scan(); return; }
            begin_global_station_fox_hunt();
        }
        wifi_hop_tick_ = 0; wifi_tune_failed_frequency_ = 0;
        publish_wifi_scan(); return;
    }
    if (wifi_view_ == 23) return;
    if (wifi_networks_.empty() || (wifi_view_ == 0 && wifi_visible_indices().empty())) return;
    if (wifi_view_ == 0) { wifi_view_ = 4; wifi_operation_index_ = 0; }
    else if (wifi_view_ == 4) {
        if ((wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Traffic) ||
             wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Fox)) &&
            !resume_wifi_capture_for_target(4)) { publish_wifi_scan(); return; }
        if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Information)) { wifi_view_ = 1; wifi_info_tab_ = 0; }
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Clients)) { wifi_view_ = 2; wifi_client_index_ = 0; }
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Traffic)) {
            const auto mhz = wifi_networks_[wifi_scan_detail_index_].frequency_mhz;
            if (pcap_capture_.active() && pcap_capture_.filter().scope != platform::pcap::Scope::All &&
                pcap_capture_.filter().frequency_mhz != mhz) {
                wifi_scan_error_ = "Stop target PCAP to change channel";
                publish_wifi_scan(); return;
            }
            if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), static_cast<unsigned>(mhz)) == wifi_frequencies_.end()) {
                wifi_scan_error_ = "AP channel not available";
                publish_wifi_scan();
                return;
            }
            wifi_scan_error_.clear();
            wifi_feed_target_ = wifi_networks_[wifi_scan_detail_index_].bssid;
            wifi_feed_station_ = false; wifi_feed_frames_.clear(); wifi_feed_count_ = 0; wifi_feed_offset_ = 0;
            wifi_view_ = 6;
        }
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Deauth)) open_deauth_targets();
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Csa)) prepare_csa_target();
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Handshake)) open_handshake_targets();
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::Fox)) begin_wifi_fox_hunt(false);
        else if (wifi_operation_index_ == static_cast<std::size_t>(ApOperation::EvilPortal)) show_evil_portal_page(wifi_scan_detail_index_);
    } else if (wifi_view_ == 2 && !wifi_networks_[wifi_scan_detail_index_].clients.empty()) {
        station_global_action_ = false;
        wifi_view_ = 5; wifi_operation_index_ = 0;
    } else if (wifi_view_ == 5) {
        if ((wifi_operation_index_ == 1 || wifi_operation_index_ == 4) &&
            !resume_wifi_capture_for_target(5)) { publish_wifi_scan(); return; }
        if (wifi_operation_index_ == 0) wifi_view_ = 3;
        else if (wifi_operation_index_ == 1) {
            const auto mhz = wifi_networks_[wifi_scan_detail_index_].frequency_mhz;
            if (pcap_capture_.active() && pcap_capture_.filter().scope != platform::pcap::Scope::All &&
                pcap_capture_.filter().frequency_mhz != mhz) {
                wifi_scan_error_ = "Stop target PCAP to change channel";
                publish_wifi_scan(); return;
            }
            if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), static_cast<unsigned>(mhz)) == wifi_frequencies_.end()) {
                wifi_scan_error_ = "AP channel not available";
                publish_wifi_scan();
                return;
            }
            wifi_scan_error_.clear();
            wifi_feed_target_ = wifi_networks_[wifi_scan_detail_index_].clients[wifi_client_index_].mac;
            wifi_feed_station_ = true; wifi_feed_frames_.clear(); wifi_feed_count_ = 0; wifi_feed_offset_ = 0;
            wifi_view_ = 6;
        }
        else if (wifi_operation_index_ == 2) prepare_deauth(platform::wireless::DeauthScope::SelectedStations, wifi_client_index_);
        else if (wifi_operation_index_ == 4) begin_wifi_fox_hunt(true);
    }
    wifi_hop_tick_ = 0;
    wifi_tune_failed_frequency_ = 0;
    wifi_scan_details_expanded_ = wifi_view_ != 0;
    publish_wifi_scan();
}

void BaseViewModel::wifi_back() {
    if (wifi_view_ == 21) {
        if (probe_requests_from_karma_) show_karma_page();
        else show_dashboard_page();
        return;
    }
    if (wifi_view_ == 8 && station_inventory_entry_) { show_dashboard_page(); return; }
    if (wifi_view_ == 23) { wifi_view_ = 22; publish_wifi_scan(); return; }
    if (wifi_view_ == 22) { station_global_action_ = false; wifi_view_ = 8; publish_wifi_scan(); return; }
    if (wifi_view_ == 19) { show_dashboard_page(); return; }
    if (wifi_view_ == 20 && attack_kind_ == AttackKind::Csa) { request_attack_stop("Stopped by user"); return; }
    if (wifi_view_ == 20) { wifi_view_ = csa_from_operations_ ? 4 : 19; publish_wifi_scan(); return; }
    if (wifi_view_ == 16) { show_dashboard_page(); return; }
    if (wifi_view_ == 17) { wifi_view_ = deauth_entry_ ? 16 : 4; publish_wifi_scan(); return; }
    if (wifi_view_ == 18 && attack_kind_ == AttackKind::Deauth) { request_attack_stop("Stopped by user"); return; }
    if (wifi_view_ == 18) { wifi_view_ = deauth_from_station_ ? 5 : 17; publish_wifi_scan(); return; }
    if (wifi_view_ == 24) { wifi_view_ = 4; publish_wifi_scan(); return; }
    if (wifi_view_ == 25 && attack_kind_ == AttackKind::Handshake) { request_attack_stop("Stopped by user"); return; }
    if (wifi_view_ == 25) { wifi_view_ = handshake_finished_ ? 4 : 24; publish_wifi_scan(); return; }
    if (wifi_view_ == 11) { show_dashboard_page(); return; }
    if (wifi_view_ == 12) { wifi_view_ = 11; publish_wifi_scan(); return; }
    if (wifi_view_ == 13 || wifi_view_ == 14 || wifi_view_ == 15) {
        if (wifi_view_ == 14) { fox_hunt_.reset(); fox_target_ = FoxTarget::None; }
        wifi_view_ = 12; publish_wifi_scan(); return;
    }
    if (wifi_view_ == 7) { show_dashboard_page(); return; }
    if (wifi_view_ == 10) {
        fox_hunt_.reset(); fox_target_ = FoxTarget::None;
        wifi_view_ = station_global_action_ ? 22 : wifi_feed_station_ ? 5 : 4;
        wifi_scan_details_expanded_ = true;
        publish_wifi_scan();
        return;
    }
    if (wifi_view_ == 9 || wifi_view_ == 8 || (raw_session_ && wifi_view_ == 0)) wifi_view_ = 7;
    else
    if (wifi_view_ == 6) wifi_view_ = station_global_action_ ? 22 : wifi_feed_station_ ? 5 : 4;
    else if (wifi_view_ == 1 || wifi_view_ == 2) wifi_view_ = 4;
    else if (wifi_view_ == 3) wifi_view_ = 5;
    else if (wifi_view_ == 5) wifi_view_ = 2;
    else wifi_view_ = 0;
    if (wifi_view_ == 0) wifi_info_tab_ = 0;
    wifi_scan_details_expanded_ = wifi_view_ != 0;
    publish_wifi_scan();
}
bool BaseViewModel::begin_wifi_fox_hunt(bool station) {
    if (wifi_scan_detail_index_ >= wifi_networks_.size()) return false;
    if (!wifi_scan_running_) { wifi_scan_error_ = "Monitor capture unavailable"; return false; }
    const auto& ap = wifi_networks_[wifi_scan_detail_index_];
    if (station && wifi_client_index_ >= ap.clients.size()) return false;
    const auto mhz = static_cast<unsigned>(ap.frequency_mhz);
    if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), mhz) == wifi_frequencies_.end()) {
        wifi_scan_error_ = "AP channel not available";
        return false;
    }
    if (pcap_pinned_frequency() && pcap_pinned_frequency() != mhz) {
        wifi_scan_error_ = "Stop target PCAP to change channel";
        return false;
    }
    const auto& client = station ? ap.clients[wifi_client_index_] : platform::wireless::WifiNetwork::Client{};
    fox_hunt_.begin(station ? client.mac : ap.bssid, mhz);
    fox_target_ = station ? FoxTarget::Station : FoxTarget::AccessPoint;
    fox_label_ = station ? client.mac : ap.ssid;
    fox_vendor_ = station ? client.vendor : ap.vendor;
    wifi_feed_station_ = station;
    wifi_view_ = 10;
    wifi_scan_error_.clear();    wifi_hop_tick_ = 0;
    wifi_tune_failed_frequency_ = 0;
    fox_ui_tick_ = lv_tick_get();
    advance_wifi_channel();
    return true;
}
bool BaseViewModel::begin_global_station_fox_hunt() {
    if (station_cursor_ >= stations_.size() || !wifi_scan_running_) {
        wifi_scan_error_ = "Monitor capture unavailable";
        return false;
    }
    const auto& station = stations_[station_cursor_];
    const auto mhz = static_cast<unsigned>(station.frequency_mhz);
    if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), mhz) == wifi_frequencies_.end()) {
        wifi_scan_error_ = "Station channel unavailable";
        return false;
    }
    if (pcap_pinned_frequency() && pcap_pinned_frequency() != mhz) {
        wifi_scan_error_ = "Stop target PCAP to change channel";
        return false;
    }
    fox_hunt_.begin(station.mac, mhz);
    fox_target_ = FoxTarget::Station;
    fox_label_ = station.mac;
    fox_vendor_ = station.vendor;
    wifi_feed_station_ = true;
    wifi_view_ = 10;
    wifi_scan_error_.clear();
    wifi_hop_tick_ = 0;
    wifi_tune_failed_frequency_ = 0;
    fox_ui_tick_ = lv_tick_get();
    advance_wifi_channel();
    return true;
}
bool BaseViewModel::begin_pineapple_fox_hunt() {
    if (pineapple_cursor_ >= pineapple_items_.size()) return false;
    if (!wifi_scan_running_) { wifi_scan_error_ = "Monitor capture unavailable"; return false; }
    const auto& item = pineapple_items_[pineapple_cursor_];
    const auto mhz = static_cast<unsigned>(item.frequency_mhz);
    if (!mhz || std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), mhz) == wifi_frequencies_.end()) {
        wifi_scan_error_ = "Candidate channel unavailable"; return false;
    }
    if (pcap_pinned_frequency() && pcap_pinned_frequency() != mhz) {
        wifi_scan_error_ = "Stop target PCAP to change channel"; return false;
    }
    fox_hunt_.begin(item.mac, mhz);
    fox_target_ = FoxTarget::Pineapple;
    fox_label_ = item.ssid;
    fox_vendor_ = item.vendor;
    wifi_view_ = 14;
    wifi_scan_error_.clear(); wifi_hop_tick_ = 0; wifi_tune_failed_frequency_ = 0;
    fox_ui_tick_ = lv_tick_get();
    advance_wifi_channel();
    return true;
}
void BaseViewModel::toggle_list_builder() {
    if (!wifi_scan_running_) return;
    wifi_list_builder_ = !wifi_list_builder_;
    if (!wifi_list_builder_) {
        std::lock_guard<std::mutex> lock(wifi_scan_mutex_);
        incoming_frames_.clear();
        incoming_probe_requests_.clear();
    }
    publish_wifi_scan();
}
void BaseViewModel::toggle_raw_auto_hop() {
    if (!raw_session_ || !wifi_scan_running_) return;
    if (pcap_pinned_frequency()) {
        wifi_scan_error_ = "Stop target PCAP to change channel";
        publish_wifi_scan();
        return;
    }
    raw_auto_hop_ = !raw_auto_hop_;
    if (raw_auto_hop_) wifi_hop_tick_ = lv_tick_get();
    else {
        const auto found = std::find(wifi_frequencies_.begin(), wifi_frequencies_.end(), wifi_tuned_frequency_);
        if (found != wifi_frequencies_.end()) raw_channel_index_ = static_cast<std::size_t>(found - wifi_frequencies_.begin());
    }
    wifi_scan_error_.clear();
    publish_wifi_scan();
}
void BaseViewModel::step_raw_channel(int direction) {
    if (!raw_session_ || !wifi_scan_running_ || wifi_frequencies_.empty() || !direction) return;
    if (pcap_pinned_frequency()) {
        wifi_scan_error_ = "Stop target PCAP to change channel";
        publish_wifi_scan();
        return;
    }
    raw_auto_hop_ = false;
    const auto count = wifi_frequencies_.size();
    raw_channel_index_ = direction < 0 ? (raw_channel_index_ + count - 1) % count :
                                         (raw_channel_index_ + 1) % count;
    wifi_tune_failed_frequency_ = 0;
    wifi_scan_error_.clear();
    advance_wifi_channel();
    publish_wifi_scan();
}
void BaseViewModel::show_station_list() {
    if (!raw_session_ || wifi_view_ != 7) return;
    station_inventory_entry_ = false;
    station_global_action_ = false;
    wifi_view_ = 8;
    wifi_scan_details_expanded_ = true;
    publish_wifi_scan();
}
void BaseViewModel::show_station_inventory_page() {
    if (wifi_scan_running_) stop_wifi_capture();
    deauth_entry_ = false; csa_entry_ = false; raw_session_ = false;
    remote_session_ = false; pineapple_session_ = false;
    station_inventory_entry_ = true; station_cursor_ = 0; station_global_action_ = false;
    wifi_view_ = 8; wifi_scan_details_expanded_ = true;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    if (stations_.empty()) {
        start_wifi_scan(false);
        station_inventory_entry_ = true;
        wifi_view_ = 8; wifi_scan_details_expanded_ = true;
    } else wifi_scan_error_.clear();
    publish_wifi_scan();
}
void BaseViewModel::show_probe_requests_page(bool from_karma) {
    if (wifi_scan_running_) stop_wifi_capture();
    deauth_entry_ = false; csa_entry_ = false; raw_session_ = false;
    remote_session_ = false; pineapple_session_ = false;
    station_inventory_entry_ = false; probe_request_cursor_ = 0;
    probe_requests_from_karma_ = from_karma;
    wifi_view_ = 21; wifi_scan_details_expanded_ = true;
    model_.set_current_page(model::AppPage::WifiScan);
    publish_navigation();
    if (probe_requests_.empty()) {
        start_wifi_scan(false);
        wifi_view_ = 21; wifi_scan_details_expanded_ = true;
    } else wifi_scan_error_.clear();
    publish_wifi_scan();
}
void BaseViewModel::show_raw_filters() {
    if (!raw_session_ || !wifi_scan_running_) return;
    if (wifi_view_ == 9) wifi_view_ = 7;
    else { wifi_view_ = 9; raw_filter_cursor_ = 0; }
    wifi_scan_details_expanded_ = true;
    publish_wifi_scan();
}

void BaseViewModel::advance_wifi_info_tab() {
    if (wifi_view_ != 1) return;
    wifi_info_tab_ = (wifi_info_tab_ + 1) % 3;
    publish_wifi_scan();
}

bool BaseViewModel::set_light(int value) {
    if (value < 0 || light_max_ <= 0) return false;
    std::ofstream file(brightness_path);
    file << value;
    file.close();
    if (!file) return false;
    changed_light_ = value != original_light_;
    return true;
}

bool BaseViewModel::wake_display() {
    activity_tick_ = lv_tick_get();
    if (before_dim_ < 0) return false;
    if (set_light(before_dim_)) before_dim_ = -1;
    return true;
}

void BaseViewModel::idle_display() {
    if (!model_.dim_seconds() || before_dim_ >= 0 || light_max_ <= 0 ||
        lv_tick_elaps(activity_tick_) < model_.dim_seconds() * 1000) return;
    const int current = backlight_value(brightness_path);
    const int target = std::max(1, current / 5);
    if (current > target && set_light(target)) before_dim_ = current;
    else activity_tick_ = lv_tick_get();
}

void BaseViewModel::choose_upload_policy() {
    if (!model_.trusted_profile().empty()) {
        if (!model_.set_trusted_profile("")) resource_error_ = "Could not save policy";
        return;
    }
    const auto profile = active_wifi_profile();
    if (profile.first.empty()) {
        resource_error_ = "Connect one WiFi network";
        pending_uuid_.clear();
    } else if (profile.first == pending_uuid_) {
        if (!model_.set_trusted_profile(pending_uuid_)) resource_error_ = "Could not save policy";
        pending_uuid_.clear();
    } else {
        pending_uuid_ = profile.first;
        pending_network_ = profile.second;
    }
}

void BaseViewModel::request_quit() {
    if (attack_kind_ != AttackKind::None) {
        quit_after_attack_ = true;
        request_attack_stop("Application shutdown");
        return;
    }
    if (bluetooth_raw_hci_session_.active()) {
        quit_after_bluetooth_attack_ = true;
        bluetooth_raw_hci_session_.stop();
        bluetooth_attack_state_ = BluetoothAttackState::Stopping;
        bluetooth_attack_status_ = "Application shutdown; restoring Bluetooth controller";
        return;
    }
    quit_requested_subject_.set(true);
}

void BaseViewModel::wifi_scan_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<BaseViewModel*>(lv_timer_get_user_data(timer));
    if (self) {
        if (self->evidence_job_.valid() &&
            self->evidence_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            self->evidence_message_ = self->evidence_job_.get();
            self->evidence_view_ = EvidenceView::Files;
            self->evidence_cursor_ = self->evidence_file_cursor_;
            self->evidence_generation_.set(self->evidence_generation_.value() + 1);
        }
        if (self->model_.current_page() == model::AppPage::RadioSetup &&
            !self->radio_busy() && lv_tick_elaps(self->radio_refresh_tick_) >= 4000)
            self->load_radios({}, false, false, false);
        if (self->model_.current_page() == model::AppPage::LanHosts &&
            !self->lan_offline_ &&
            self->lan_interface_index_ < self->lan_interfaces_.size()) {
            auto snapshot = self->lan_session_.snapshot();
            if (snapshot.generation != self->lan_snapshot_.generation) {
                self->lan_snapshot_ = std::move(snapshot);
                if (!self->lan_selected_ip_.empty()) {
                    const auto found = std::find_if(self->lan_snapshot_.hosts.begin(), self->lan_snapshot_.hosts.end(),
                        [&](const auto& host) { return host.ip == self->lan_selected_ip_; });
                    if (found != self->lan_snapshot_.hosts.end())
                        self->lan_cursor_ = static_cast<std::size_t>(found - self->lan_snapshot_.hosts.begin());
                }
                if (self->lan_view_ == LanView::Hosts || self->lan_view_ == LanView::ServiceResults) {
                    const auto visible = self->lan_visible_hosts();
                    if (!visible.empty() &&
                        std::find(visible.begin(), visible.end(), self->lan_cursor_) == visible.end()) {
                        self->lan_cursor_ = visible.front();
                        self->lan_selected_ip_ = self->lan_snapshot_.hosts[self->lan_cursor_].ip;
                    }
                }
                self->lan_generation_.set(self->lan_generation_.value() + 1);
            }
        }
        if (self->model_.current_page() == model::AppPage::LanTools) {
            auto activity = self->lan_activity_session_.snapshot();
            auto udp = self->lan_udp_session_.snapshot();
            if (activity.generation != self->lan_activity_snapshot_.generation ||
                udp.generation != self->lan_udp_snapshot_.generation) {
                const auto previous = self->lan_activity_snapshot_.events.size();
                const auto old_total = self->lan_activity_snapshot_.total;
                const bool follow = self->lan_tools_view_ == LanToolsView::Activity &&
                    (previous == 0 || self->lan_tools_cursor_ >= previous - 1);
                const auto old_udp_count = self->lan_udp_snapshot_.results.size();
                const bool follow_udp = self->lan_tools_view_ == LanToolsView::UdpResults &&
                    (old_udp_count == 0 || self->lan_tools_cursor_ >= old_udp_count - 1);
                if (activity.total > old_total && self->lan_tools_interface()) {
                    const auto count = std::min<std::size_t>(activity.events.size(), activity.total - old_total);
                    for (auto index = activity.events.size() - count; index < activity.events.size(); ++index) {
                        const auto& event = activity.events[index];
                        if (self->lan_session_.observe_passive(*self->lan_tools_interface(), event.ip,
                                                               event.mac, event.protocol)) {
                            const auto key = self->lan_tools_interface()->name + "/" +
                                             self->lan_tools_interface()->address;
                            if (self->lan_scan_interface_ != key) {
                                self->lan_created_ = static_cast<std::int64_t>(std::time(nullptr));
                                self->lan_scan_methods_ = 0;
                            }
                            self->lan_scan_interface_ = key;
                        }
                    }
                }
                self->lan_activity_snapshot_ = std::move(activity);
                self->lan_udp_snapshot_ = std::move(udp);
                if (follow && !self->lan_activity_snapshot_.events.empty())
                    self->lan_tools_cursor_ = self->lan_activity_snapshot_.events.size() - 1;
                if (follow_udp && !self->lan_udp_snapshot_.results.empty())
                    self->lan_tools_cursor_ = self->lan_udp_snapshot_.results.size() - 1;
                self->lan_tools_generation_.set(self->lan_tools_generation_.value() + 1);
            }
        }
        self->apply_pending_monitor_reconcile();
        if (self->evil_portal_session_.active()) {
            const auto events = self->evil_portal_session_.poll();
            for (const auto& event : events) {
                if (event.kind == platform::evil_portal::EventKind::CapturedSubmission) {
                    const bool follow = self->evil_portal_live_follow_ || self->evil_portal_events_.empty();
                    self->evil_portal_events_.push_back(event);
                    ++self->evil_portal_capture_count_;
                    while (self->evil_portal_events_.size() > 32) {
                        self->evil_portal_events_.pop_front();
                        if (!follow && self->evil_portal_cursor_ > 0) --self->evil_portal_cursor_;
                    }
                    if (follow) {
                        self->evil_portal_cursor_ = self->evil_portal_events_.size() - 1;
                        self->evil_portal_live_follow_ = true;
                    }
                } else if (event.kind == platform::evil_portal::EventKind::ClientCount) {
                    self->evil_portal_connected_clients_ = event.connected_clients;
                } else {
                    self->evil_portal_message_ = event.value;
                    if (self->evil_portal_karma_ &&
                        event.kind == platform::evil_portal::EventKind::Status &&
                        event.name == "RUNNING" && !self->evil_portal_runtime_started_) {
                        self->evil_portal_started_tick_ = lv_tick_get();
                        self->evil_portal_runtime_started_ = true;
                    }
                }
            }
            if (!events.empty())
                self->evil_portal_generation_.set(self->evil_portal_generation_.value() + 1);
            if (self->evil_portal_karma_ &&
                (self->evil_portal_view_ == EvilPortalView::Live ||
                 self->evil_portal_view_ == EvilPortalView::LiveDetail)) {
                const auto remaining = self->evil_portal_seconds_remaining();
                if (remaining != self->evil_portal_last_remaining_) {
                    self->evil_portal_last_remaining_ = remaining;
                    self->evil_portal_generation_.set(self->evil_portal_generation_.value() + 1);
                }
            }
        }
        if (!self->evil_portal_session_.active() &&
            (self->evil_portal_view_ == EvilPortalView::Live ||
             self->evil_portal_view_ == EvilPortalView::LiveDetail)) {
            self->evil_portal_view_ = EvilPortalView::Review;
            self->evil_portal_message_ = self->evil_portal_session_.status();
            const auto restore = self->restore_evil_portal_monitor();
            if (!restore.empty()) self->evil_portal_message_ += "; " + restore;
            self->evil_portal_generation_.set(self->evil_portal_generation_.value() + 1);
        }
        if (self->update_job_.valid() &&
            self->update_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { self->update_result_ = self->update_job_.get(); }
            catch (const std::exception&) { self->update_result_ = {"error", {}, {}, "Update check failed", {}}; }
            self->update_note_offset_ = 0;
            self->update_generation_.set(self->update_generation_.value() + 1);
        }
        if (self->c5_job_.valid()) {
            const auto progress = platform::c5firmware::progress();
            if (progress != self->c5_progress_) {
                self->c5_progress_ = progress;
                self->c5_generation_.set(self->c5_generation_.value() + 1);
            }
            if (self->c5_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                try { self->c5_result_ = self->c5_job_.get(); }
                catch (const std::exception&) { self->c5_result_ = {"error", "C5 operation failed"}; }
                self->c5_version_cursor_ = 0;
                self->c5_port_cursor_ = 0;
                self->c5_generation_.set(self->c5_generation_.value() + 1);
            }
        }
        if (self->recon_job_.valid() &&
            self->recon_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            ReconJobResult result;
            try { result = self->recon_job_.get(); }
            catch (const std::exception&) { result.message = "USB operation failed"; }
            self->recon_message_ = result.message;
            if (result.ok && self->recon_job_kind_ == ReconJobKind::Devices) {
                self->recon_usb_devices_ = std::move(result.devices);
            } else if (result.ok && self->recon_job_kind_ == ReconJobKind::Mount &&
                       self->recon_usb_cursor_ < self->recon_usb_devices_.size() && !result.devices.empty()) {
                self->recon_usb_devices_[self->recon_usb_cursor_] = std::move(result.devices.front());
                self->recon_usb_files_ = std::move(result.files);
                self->recon_view_ = ReconView::UsbFiles;
                self->recon_cursor_ = 0;
            } else if (result.ok && self->recon_job_kind_ == ReconJobKind::Import) {
                self->recon_session_ = std::move(result.session);
                self->recon_files_ = platform::recon::list();
                self->recon_view_ = ReconView::Categories;
                self->recon_cursor_ = 0;
            }
            self->recon_job_kind_ = ReconJobKind::None;
            self->recon_generation_.set(self->recon_generation_.value() + 1);
        } else if (self->recon_job_.valid() && self->recon_job_kind_ == ReconJobKind::Import &&
                   self->model_.current_page() == model::AppPage::ReconSessions) {
            self->recon_generation_.set(self->recon_generation_.value() + 1);
        }
        if (self->wardrive_upload_job_.valid() &&
            self->wardrive_upload_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            self->wardrive_message_ = self->wardrive_upload_job_.get();
            self->last_upload_result_ = self->wardrive_message_;
            self->refresh_wardrive_files();
        } else if (self->wardrive_upload_job_.valid() &&
                   self->model_.current_page() == model::AppPage::WardriveFiles &&
                   lv_tick_elaps(self->wardrive_progress_tick_) >= 250) {
            self->wardrive_progress_tick_ = lv_tick_get();
            self->wardrive_files_generation_.set(self->wardrive_files_generation_.value() + 1);
        }
        if (self->wardrive_stats_job_.valid() &&
            self->wardrive_stats_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto result = self->wardrive_stats_job_.get();
                if (result.first.message != "Stats request cancelled")
                    self->wigle_account_stats_ = std::move(result.first);
                if (result.second.message != "Stats request cancelled")
                    self->wdg_account_stats_ = std::move(result.second);
            } catch (const std::exception&) {
                self->wigle_account_stats_ = {false, "Stats request failed"};
                self->wdg_account_stats_ = self->wigle_account_stats_;
            }
            self->wardrive_stats_generation_.set(self->wardrive_stats_generation_.value() + 1);
            if (self->wardrive_stats_refresh_pending_ &&
                self->model_.current_page() == model::AppPage::WardriveStats) {
                self->wardrive_stats_refresh_pending_ = false;
                self->refresh_wardrive_stats();
            } else {
                self->wardrive_stats_refresh_pending_ = false;
            }
        }
        if (self->pcap_devices_job_.valid() &&
            self->pcap_devices_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto selected = self->pcap_device_cursor_ < self->pcap_devices_.size() ?
                self->pcap_devices_[self->pcap_device_cursor_].interface : std::string{};
            self->pcap_devices_ = self->pcap_devices_job_.get();
            const auto found = std::find_if(self->pcap_devices_.begin(), self->pcap_devices_.end(),
                [&](const auto& item) { return item.interface == selected; });
            self->pcap_device_cursor_ = found == self->pcap_devices_.end() ?
                std::min(self->pcap_device_cursor_, self->pcap_devices_.empty() ? std::size_t{0} : self->pcap_devices_.size() - 1) :
                static_cast<std::size_t>(std::distance(self->pcap_devices_.begin(), found));
            if (!self->pcap_export_result_visible_)
                self->pcap_message_ = self->pcap_devices_.empty() ? "Insert a USB storage device" :
                                      "Select USB storage for Marauder/pcap";
            self->pcap_device_refresh_tick_ = lv_tick_get();
            self->pcap_files_generation_.set(self->pcap_files_generation_.value() + 1);
        }
        if (self->pcap_mount_job_.valid() &&
            self->pcap_mount_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto mounted = self->pcap_mount_job_.get();
            self->pcap_message_ = mounted.first.message;
            if (!mounted.first.ok) self->last_export_result_ = self->pcap_message_;
            if (mounted.first.ok && self->pcap_device_cursor_ < self->pcap_devices_.size()) {
                self->pcap_devices_[self->pcap_device_cursor_] = std::move(mounted.second);
                self->pcap_export_activate();
            } else {
                self->pcap_export_result_visible_ = true;
                self->pcap_files_generation_.set(self->pcap_files_generation_.value() + 1);
            }
        }
        if (self->pcap_export_job_.valid() &&
            self->pcap_export_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto result = self->pcap_export_job_.get();
            self->pcap_message_ = result.message;
            self->last_export_result_ = self->pcap_message_;
            self->pcap_export_result_visible_ = true;
            self->pcap_export_cancel_->store(false);
            self->pcap_device_refresh_tick_ = lv_tick_get();
            self->pcap_files_generation_.set(self->pcap_files_generation_.value() + 1);
        } else if (self->pcap_export_job_.valid() && self->model_.current_page() == model::AppPage::PcapFiles) {
            self->pcap_files_generation_.set(self->pcap_files_generation_.value() + 1);
        } else if (self->pcap_view_ == PcapView::Devices && self->model_.current_page() == model::AppPage::PcapFiles &&
                   !self->pcap_devices_job_.valid() && !self->pcap_mount_job_.valid() &&
                   lv_tick_elaps(self->pcap_device_refresh_tick_) >= 1000) {
            self->refresh_pcap_devices(false);
        }
        if (self->portal_mount_job_.valid() &&
            self->portal_mount_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto mounted = self->portal_mount_job_.get();
            self->portal_message_ = mounted.first.message;
            if (!mounted.first.ok) self->portal_summary_ = true;
            const auto device = std::find_if(self->portal_mounts_.begin(), self->portal_mounts_.end(), [&](const auto& item) {
                return item.interface == mounted.second.interface && item.device_id == mounted.second.device_id &&
                       item.disk_sequence == mounted.second.disk_sequence;
            });
            if (mounted.first.ok && device != self->portal_mounts_.end()) {
                self->portal_mount_cursor_ = static_cast<std::size_t>(std::distance(self->portal_mounts_.begin(), device));
                self->portal_mounts_[self->portal_mount_cursor_] = std::move(mounted.second);
                self->portal_view_ = PortalView::External;
                self->portal_cursor_ = 0;
                self->start_portal_listing();
            }
            self->portal_refresh_tick_ = lv_tick_get();
            self->portal_files_generation_.set(self->portal_files_generation_.value() + 1);
        }
        if (self->portal_list_job_.valid() &&
            self->portal_list_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto listing = self->portal_list_job_.get();
            self->portal_message_ = listing.message;
            if (listing.ok) {
                self->portal_external_files_ = std::move(listing.files);
                self->portal_selected_.assign(self->portal_external_files_.size(), false);
                self->portal_cursor_ = 0;
            } else {
                self->portal_summary_ = true;
                self->portal_view_ = PortalView::Devices;
                self->portal_cursor_ = self->portal_mount_cursor_;
                self->portal_external_files_.clear();
                self->portal_selected_.clear();
            }
            self->portal_refresh_tick_ = lv_tick_get();
            self->portal_files_generation_.set(self->portal_files_generation_.value() + 1);
        }
        if (self->portal_import_job_.valid() &&
            self->portal_import_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            self->portal_message_ = self->portal_import_job_.get();
            self->portal_summary_ = true;
            self->portal_import_cancel_ = false;
            self->portal_import_total_ = 0;
            self->portal_import_done_ = 0;
            self->refresh_portal_storage();
        } else if (self->portal_import_job_.valid() &&
                   self->model_.current_page() == model::AppPage::PortalFiles) {
            self->portal_files_generation_.set(self->portal_files_generation_.value() + 1);
        } else if (!self->portal_mount_job_.valid() && !self->portal_list_job_.valid() &&
                   self->model_.current_page() == model::AppPage::PortalFiles &&
                   lv_tick_elaps(self->portal_refresh_tick_) >= 1000) {
            self->refresh_portal_storage();
        }
        if (self->portal_credentials_read_job_.valid() &&
            self->portal_credentials_read_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto result = self->portal_credentials_read_job_.get();
            self->portal_credentials_message_ = result.message;
            if (result.ok) {
                self->portal_credentials_selected_name_ = self->selected_portal_credentials_name();
                self->portal_credential_entries_ = std::move(result.entries);
                self->portal_credentials_view_ = PortalCredentialView::Entries;
                self->portal_credentials_cursor_ = 0;
                self->portal_credentials_detail_page_ = 0;
            }
            self->portal_credentials_cancel_->store(false);
            self->portal_credentials_generation_.set(self->portal_credentials_generation_.value() + 1);
        }
        if (self->portal_credentials_export_job_.valid() &&
            self->portal_credentials_export_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto result = self->portal_credentials_export_job_.get();
            self->portal_credentials_message_ = result.message;
            if (result.ok) {
                self->portal_credentials_view_ = PortalCredentialView::Files;
                self->portal_credentials_cursor_ = 0;
                self->portal_credentials_selected_name_.clear();
            }
            self->portal_credentials_cancel_->store(false);
            self->portal_credentials_generation_.set(self->portal_credentials_generation_.value() + 1);
        }
        if (self->credential_devices_job_.valid() &&
            self->credential_devices_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            self->credential_import_devices_ = self->credential_devices_job_.get();
            self->credential_import_cursor_ = 0;
            self->credential_import_message_ = self->credential_import_devices_.empty() ?
                "Insert a USB storage device" : "Select USB storage";
            self->credential_import_generation_.set(self->credential_import_generation_.value() + 1);
        }
        if (self->credential_mount_job_.valid() &&
            self->credential_mount_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto mounted = self->credential_mount_job_.get();
            self->credential_import_message_ = mounted.first.message;
            if (mounted.first.ok && self->credential_import_device_cursor_ < self->credential_import_devices_.size()) {
                self->credential_import_devices_[self->credential_import_device_cursor_] = std::move(mounted.second);
                self->start_credential_inspection();
            } else self->credential_import_generation_.set(self->credential_import_generation_.value() + 1);
        }
        if (self->credential_inspect_job_.valid() &&
            self->credential_inspect_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto inspected = self->credential_inspect_job_.get();
            self->credential_import_message_ = inspected.message;
            if (inspected.ok) {
                self->credential_import_view_ = CredentialImportView::Fields;
                self->credential_import_fields_ = std::move(inspected.fields);
                self->credential_import_found_mask_ = inspected.found_mask;
                self->credential_import_cursor_ = 0;
                self->credential_import_marked_.fill(false);
            }
            self->credential_import_generation_.set(self->credential_import_generation_.value() + 1);
        }
        if (self->credential_import_job_.valid() &&
            self->credential_import_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto imported = self->credential_import_job_.get();
            self->credential_import_message_ = imported.message;
            if (imported.ok && imported.imported) {
                const auto changed = self->credential_import_pending_mask_ & self->credential_import_found_mask_;
                if (changed & (platform::portal::kCredentialWigleApiName |
                               platform::portal::kCredentialWigleTokenKey)) self->wigle_check_ = "Not checked";
                if (changed & platform::portal::kCredentialWdgWarsApiKey) self->wdg_check_ = "Not checked";
                self->credential_import_marked_.fill(false);
                self->marauder_menu_generation_subject_.set(self->marauder_menu_generation_subject_.value() + 1);
            }
            self->credential_import_pending_mask_ = 0;
            self->credential_import_generation_.set(self->credential_import_generation_.value() + 1);
        }
        if (self->credential_check_job_.valid() &&
            self->credential_check_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto result = self->credential_check_job_.get();
            auto& status = self->credential_check_service_ == "wigle" ? self->wigle_check_ : self->wdg_check_;
            if (status == "Checking")
                status = result.ok ? "Valid" : result.message.find("invalid") != std::string::npos ? "Invalid" : "Unavailable";
            self->resource_error_ = result.message;
            self->marauder_menu_generation_subject_.set(self->marauder_menu_generation_subject_.value() + 1);
        }
        if (self->map_job_.valid()) {
            if (self->map_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                self->map_message_ = self->map_job_.get();
                if (self->map_deleting_) {
                    if (self->map_message_ == "Map deleted" && self->model_.map_pack() == self->map_download_pack_) {
                        unsigned fallback = 0;
                        bool has_fallback = false;
                        for (unsigned i = 0; i < platform::maps::pack_count(); ++i)
                            if (platform::maps::installed(i)) {
                                fallback = i;
                                has_fallback = true;
                                break;
                            }
                        const auto fallback_zoom = has_fallback ? platform::maps::installed_zoom(fallback) : 6;
                        if (self->model_.set_map_pack(fallback) &&
                            self->model_.set_map_zoom(std::clamp(fallback_zoom, 1u, 6u)))
                            self->map_message_ = has_fallback ? "Map deleted; Remote ID reset" :
                                "Map deleted; Remote ID grid only";
                    }
                    self->map_deleting_ = false;
                } else if ((self->map_message_ == "Map installed" || self->map_message_ == "Local map installed" || self->map_message_ == "Area map installed") &&
                    self->model_.set_map_zoom(self->map_download_zoom_) && self->model_.set_map_pack(self->map_download_pack_))
                    self->map_message_ = self->model_.censor_enabled() ?
                        "Installed; Censor hides map tiles" : "Installed and selected for Remote ID";
                self->last_map_result_ = self->map_message_;
                ++self->map_storage_revision_;
                self->map_generation_.set(self->map_generation_.value() + 1);
            } else if (self->model_.current_page() == model::AppPage::MapPacks &&
                       lv_tick_elaps(self->map_progress_tick_) >= 250) {
                self->map_progress_tick_ = lv_tick_get();
                self->map_generation_.set(self->map_generation_.value() + 1);
            }
        }
        self->idle_display();
        if (self->monitor_restore_job_.valid() &&
            self->monitor_restore_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto restored = self->monitor_restore_job_.get();
            for (const auto& id : restored.started) self->active_monitor_ids_.insert(id);
            if (!restored.adapters.empty()) self->adapters_ = std::move(restored.adapters);
            const auto& selected_id = self->model_.selected_adapter_id();
            self->monitor_owner_ = self->active_monitor_ids_.count(selected_id) ? selected_id : "";
            if (!restored.message.empty()) self->adapter_error_ = std::move(restored.message);
            self->publish_adapter_detail();
        }
        if (self->monitor_job_.valid()) {
            if (self->monitor_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                auto completed = self->monitor_job_.get();
                const auto health = self->monitor_session_for(self->monitor_pending_id_).health();
                const bool confirmed = completed.confirmed &&
                    platform::monitor_generation_current(completed.generation, health.generation);
                if (confirmed && !completed.adapter.stable_id.empty()) {
                    const auto cached = std::find_if(self->adapters_.begin(), self->adapters_.end(), [&](const auto& item) {
                        return item.stable_id == completed.adapter.stable_id;
                    });
                    if (cached != self->adapters_.end()) {
                        completed.adapter.frequencies = cached->frequencies;
                        completed.adapter.bands = cached->bands;
                        completed.adapter.monitor_mode = cached->monitor_mode;
                        completed.adapter.capability_note = cached->capability_note;
                        *cached = completed.adapter;
                    }
                }
                if (completed.message == "Monitor on" && confirmed) {
                    self->active_monitor_ids_.insert(self->monitor_pending_id_);
                    if (!self->model_.set_monitor_preference(self->monitor_pending_id_, true))
                        self->adapter_error_ = "Monitor on; preference not saved";
                } else if (completed.message == "Monitor off" && confirmed) {
                    self->active_monitor_ids_.erase(self->monitor_pending_id_);
                    if (!self->model_.set_monitor_preference(self->monitor_pending_id_, false))
                        self->adapter_error_ = "Monitor off; preference not saved";
                } else if (!confirmed) {
                    self->active_monitor_ids_.erase(self->monitor_pending_id_);
                    if (self->monitor_owner_ == self->monitor_pending_id_) self->monitor_owner_.clear();
                }
                self->monitor_owner_ = self->active_monitor_ids_.count(self->model_.selected_adapter_id()) ?
                    self->model_.selected_adapter_id() : "";
                self->monitor_pending_name_.clear();
                self->monitor_pending_ifindex_.clear();
                self->monitor_pending_id_.clear();
                if (self->adapter_error_.find("preference not saved") == std::string::npos)
                    self->adapter_error_ = completed.message == "Monitor on" && !confirmed ?
                        "Monitor start discarded: adapter identity changed or helper died" :
                        completed.message == "Monitor off" && !confirmed ?
                        "Monitor stop unconfirmed after adapter recreation" : completed.message;
                self->publish_adapter_detail();
            } else if (!self->monitor_status_tick_ || lv_tick_elaps(self->monitor_status_tick_) >= 500) {
                self->monitor_status_tick_ = lv_tick_get();
                self->refresh_pending_monitor_status();
            }
        }
        self->finish_gnss_power();
        self->update_gps_status();
        self->update_attack_session();
        self->process_cluster_records();
        self->finish_wifi_scan_if_ready();
        const auto pcap_error = self->pcap_capture_.take_error();
        if (!pcap_error.empty()) {
            self->pcap_status_.set("PCAP!");
            self->pcap_message_ = pcap_error;
            if (self->attack_kind_ == AttackKind::Handshake) {
                self->request_attack_stop("PCAP failure: " + pcap_error);
                self->attack_terminal_state_ = AttackState::Error;
            }
            self->refresh_pcap_files();
        }
        if (self->wifi_capture_failed_.exchange(false)) {
            self->stop_wifi_capture();
            self->wifi_scan_error_ = "Monitor capture stopped";
            if (self->wifi_view_ == 10) {
                self->wifi_view_ = self->station_global_action_ ? 22 : self->wifi_feed_station_ ? 5 : 4;
                self->wifi_scan_details_expanded_ = true;
            }
            if (self->wifi_view_ == 14) self->wifi_view_ = 12;
            if (self->remote_view_ == 3 && self->fox_hunt_.frequency_mhz() != 0) {
                self->remote_view_ = 1;
                self->remote_message_ = "Monitor capture stopped";
                self->publish_remote();
            }
            self->publish_wifi_scan();
        }
        self->advance_wifi_channel();
        self->finish_radio_setting();
        self->update_gps_tool();
        self->update_bluetooth_capture();
        self->update_bluetooth_attack();
        self->update_remote_bluetooth();
    }
}

void BaseViewModel::finish_wifi_scan_if_ready() {
    std::vector<platform::wireless::FrameObservation> incoming;
    std::vector<platform::wireless::FrameSummary> summaries;
    std::vector<platform::remote_id::Packet> remote;
    std::vector<platform::wireless::PineappleObservation> pineapple;
    std::vector<platform::wireless::ProbeRequestObservation> probe_requests;
    std::vector<platform::wireless::PwnagotchiObservation> pwnagotchi;
    std::unordered_map<unsigned, platform::wireless::ChannelActivity> channel_counts;
    {
        std::lock_guard<std::mutex> lock(wifi_scan_mutex_);
        incoming.swap(incoming_frames_);
        summaries.swap(incoming_summaries_);
        remote.swap(incoming_remote_);
        pineapple.swap(incoming_pineapple_);
        probe_requests.swap(incoming_probe_requests_);
        pwnagotchi.swap(incoming_pwnagotchi_);
        channel_counts.swap(incoming_channel_counts_);
    }
    const auto now = lv_tick_get();
    if ((fox_target_ == FoxTarget::AccessPoint || fox_target_ == FoxTarget::Station ||
         fox_target_ == FoxTarget::Pineapple) &&
        wifi_tuned_frequency_ == fox_hunt_.frequency_mhz()) {
        for (const auto& frame : summaries)
            fox_hunt_.observe(frame.sender, static_cast<unsigned>(frame.frequency_mhz),
                              frame.rssi, frame.has_rssi, now);
    }
    if (raw_session_ || remote_session_) finish_remote_observations(remote);
    if (!pineapple.empty()) finish_pineapple_observations(pineapple);
    if (channel_session_) {
        for (const auto& [frequency, counts] : channel_counts)
            channel_activity_.add(frequency, counts);
    }
    if (pwnagotchi_session_) {
        for (auto& observation : pwnagotchi) {
            if (pwnagotchi_view_ == 3 && pwnagotchi_cursor_ < pwnagotchi_items_.size() &&
                observation.name == pwnagotchi_items_[pwnagotchi_cursor_].name)
                pwnagotchi_fox_.observe(observation.mac, static_cast<unsigned>(observation.frequency_mhz),
                                        observation.rssi, observation.has_rssi, now);
            auto found = std::find_if(pwnagotchi_items_.begin(), pwnagotchi_items_.end(),
                [&](const auto& item) { return item.name == observation.name && item.mac == observation.mac; });
            if (found != pwnagotchi_items_.end()) observation.beacons += found->beacons;
            observation.last_seen_ms = now;
            if (found != pwnagotchi_items_.end()) *found = std::move(observation);
            else if (pwnagotchi_items_.size() < 64) pwnagotchi_items_.push_back(std::move(observation));
        }
    }
    const auto learn_station = [&](const platform::wireless::StationObservation& observation) {
        const auto protected_index = wifi_view_ == 8 || station_global_action_ ? station_cursor_ :
            static_cast<std::size_t>(-1);
        if (!platform::wireless::merge_station(stations_, observation, now, 512, protected_index)) return;
        auto found = std::find_if(stations_.begin(), stations_.end(), [&](const auto& item) {
            return item.mac == observation.mac;
        });
        if (found != stations_.end() && found->vendor.empty())
            found->vendor = platform::wireless::vendor_for_mac(found->mac);
    };
    for (const auto& request : probe_requests) {
        platform::wireless::merge_probe_request(probe_requests_, request, 256);
        learn_station({request.station, "", request.frequency_mhz, request.rssi,
                       request.has_rssi, true, platform::wireless::StationEvidence::Probe});
    }
    const bool fox_refresh = (fox_hunt_.active() || pwnagotchi_fox_.active()) &&
                             lv_tick_elaps(fox_ui_tick_) >= 500;
    if (fox_refresh) fox_ui_tick_ = now;
    if (remote_session_) { if (fox_refresh) publish_remote(); return; }
    if (incoming.empty() && summaries.empty() && probe_requests.empty()) {
        if (fox_refresh || !pwnagotchi.empty()) publish_wifi_scan();
        return;
    }
    if (raw_session_) {
        for (const auto& frame : summaries) {
            if (raw_filter_mask_ && !(raw_filter_mask_ & platform::wireless::frame_kind_bit(frame.kind))) continue;
            ++raw_displayed_count_;
            if (raw_feed_frames_.size() == 128) raw_feed_frames_.pop_front();
            raw_feed_frames_.push_back(frame);
            if (raw_feed_offset_) raw_feed_offset_ = std::min(raw_feed_offset_ + 1, raw_feed_frames_.size() - 1);
        }
    }
    if ((wifi_view_ == 6 && (station_global_action_ ? station_cursor_ < stations_.size() :
                             wifi_scan_detail_index_ < wifi_networks_.size()) ||
         wifi_view_ == 15 && pineapple_cursor_ < pineapple_items_.size()) && !wifi_feed_target_.empty()) {
        const int channel = wifi_view_ == 15 ? pineapple_items_[pineapple_cursor_].frequency_mhz :
            station_global_action_ ? wifi_feed_frequency_ : wifi_networks_[wifi_scan_detail_index_].frequency_mhz;
        for (auto& frame : summaries) {
            if (!platform::wireless::frame_matches_target(frame, wifi_feed_target_, channel)) continue;
            ++wifi_feed_count_;
            if (wifi_feed_frames_.size() == 128) wifi_feed_frames_.pop_front();
            wifi_feed_frames_.push_back(std::move(frame));
            if (wifi_feed_offset_) wifi_feed_offset_ = std::min(wifi_feed_offset_ + 1, wifi_feed_frames_.size() - 1);
        }
    }
    bool wardrive_feed_changed = false;
    for (const auto& frame : incoming) {
        if (!frame.client.empty())
            learn_station({frame.client, frame.bssid, frame.frequency_mhz, frame.rssi,
                           frame.has_rssi, frame.client_transmitted, frame.station_evidence});
        // The bounded recon list must not limit a wardrive's counts or CSV rows.
        if (wardrive_session_ && gps_log_.active() && frame.beacon) {
            int32_t lat{}, lon{};
            if (gps_session_.position(lat, lon) && !geofence_blocks(lat, lon)) {
                const auto frequency = frame.advertised_frequency_mhz ?
                    frame.advertised_frequency_mhz : frame.frequency_mhz;
                if (!gps_log_.access_point(frame.bssid, frame.raw_ssid,
                                           platform::wireless::channel_number(frequency),
                                           frequency,
                                           frame.has_rssi ? frame.rssi : -128, frame.security, lat, lon))
                    gps_tool_message_ = "GPS file write failed";
                else {
                    if (wardrive_channels_.observe(frame.bssid, frequency,
                                                   frame.advertised_frequency_mhz != 0)) {
                        add_wardrive_sighting(false, frame.ssid.empty() ? "[hidden/unknown]" : frame.ssid,
                                              frame.bssid);
                        wardrive_feed_changed = true;
                    } else if (!frame.ssid.empty()) {
                        for (auto& sighting : wardrive_sightings_)
                            if (!sighting.bluetooth && sighting.address == frame.bssid &&
                                sighting.name == "[hidden/unknown]") {
                                sighting.name = frame.ssid;
                                wardrive_feed_changed = true;
                            }
                    }
                    add_wardrive_map_point(false, frame.bssid, lat, lon);
                }
            }
        }
        auto ap = std::find_if(wifi_networks_.begin(), wifi_networks_.end(), [&](const auto& item) { return item.bssid == frame.bssid; });
        if (ap == wifi_networks_.end()) {
            if (wifi_networks_.size() >= 512) {
                if (wifi_view_ >= 16 && wifi_view_ <= 20) continue;
                std::size_t stale = wifi_networks_.size();
                std::uint32_t oldest = 60000;
                for (std::size_t i = 0; i < wifi_networks_.size(); ++i) {
                    if (i == wifi_scan_detail_index_ ||
                        wifi_networks_[i].bssid == wifi_feed_target_ ||
                        (pcap_capture_.active() &&
                         wifi_networks_[i].bssid == pcap_capture_.filter().mac)) continue;
                    const auto age = lv_tick_elaps(wifi_networks_[i].last_seen);
                    if (age > oldest) { oldest = age; stale = i; }
                }
                if (stale == wifi_networks_.size()) continue;
                if (stale < csa_selected_.size()) csa_selected_[stale] = false;
                wifi_networks_[stale] = {};
                ap = wifi_networks_.begin() + static_cast<std::ptrdiff_t>(stale);
            }
            platform::wireless::WifiNetwork item;
            item.bssid = frame.bssid;
            item.ssid = frame.ssid.empty() ? "[hidden/unknown]" : frame.ssid;
            item.raw_ssid = frame.raw_ssid;
            item.beacon_ssid_hidden = frame.beacon_frame && frame.hidden_ssid;
            item.vendor = platform::wireless::vendor_for_mac(frame.bssid);
            if (ap == wifi_networks_.end()) {
                wifi_networks_.push_back(std::move(item));
                ap = std::prev(wifi_networks_.end());
            } else *ap = std::move(item);
        }
        ap->last_seen = now;
        ++ap->frames;
        if (frame.beacon) {
            if (!frame.ssid.empty()) {
                ap->ssid = frame.ssid;
                ap->raw_ssid = frame.raw_ssid;
            }
            if (frame.beacon_frame) ap->beacon_ssid_hidden = frame.hidden_ssid;
            ap->security = frame.security;
            ap->security_info = frame.security_info;
            ap->beacon_interval = frame.beacon_interval ? frame.beacon_interval : 100;
            ap->capability = frame.capability;
            if (frame.has_rssi) { ap->rssi = frame.rssi; ap->has_rssi = true; }
        }
        // Radiotap can report the tuned channel for an adjacent-channel AP.
        // Prefer the primary channel advertised in the beacon/response IEs.
        if (frame.advertised_frequency_mhz) {
            ap->frequency_mhz = frame.advertised_frequency_mhz;
            ap->channel_advertised = true;
        } else if (frame.frequency_mhz && !ap->channel_advertised &&
                   (frame.beacon || !ap->frequency_mhz)) {
            ap->frequency_mhz = frame.frequency_mhz;
        }
        ap->channel = platform::wireless::channel_number(ap->frequency_mhz);
        if (frame.client.empty()) continue;
        auto client = std::find_if(ap->clients.begin(), ap->clients.end(), [&](const auto& item) { return item.mac == frame.client; });
        if (client == ap->clients.end()) {
            if (ap->clients.size() >= 64) continue;
            ap->clients.push_back({frame.client, platform::wireless::vendor_for_mac(frame.client)});
            client = std::prev(ap->clients.end());
        }
        ++client->frames;
        client->handshake.observe(frame.eapol, frame.client_transmitted);
        if (frame.client_transmitted && frame.has_rssi) { client->rssi = frame.rssi; client->has_rssi = true; }
    }
    if (csa_entry_ && csa_selected_.size() < wifi_networks_.size())
        csa_selected_.resize(wifi_networks_.size(), false);
    if (wifi_view_ == 0) {
        const auto visible = wifi_visible_indices();
        if (!visible.empty() && std::find(visible.begin(), visible.end(), wifi_scan_detail_index_) == visible.end())
            wifi_scan_detail_index_ = visible.front();
    }
    publish_wifi_scan();
    if (wardrive_feed_changed)
        gps_tool_generation_.set(gps_tool_generation_.value() + 1);
}
void BaseViewModel::finish_pineapple_observations(std::vector<platform::wireless::PineappleObservation>& incoming) {
    const auto now = lv_tick_get();
    bool changed = false;
    for (auto& seen : incoming) {
        if (!pineapple_tracker_.observe(seen, now)) continue;
        auto item = std::find_if(pineapple_items_.begin(), pineapple_items_.end(),
                                 [&](const auto& candidate) { return candidate.mac == seen.mac; });
        if (item == pineapple_items_.end()) {
            if (pineapple_items_.size() >= 128) continue;
            if (seen.vendor == "Unknown") seen.vendor = platform::wireless::vendor_for_mac(seen.mac);
            seen.beacons = 1; seen.last_seen_ms = now;
            pineapple_items_.push_back(std::move(seen)); changed = true;
            continue;
        }
        ++item->beacons;
        item->last_seen_ms = now;
        item->clues |= seen.clues;
        item->evidence = platform::wireless::pineapple_evidence(item->clues);
        if (!seen.ssid.empty() && seen.ssid != "[hidden/unknown]") item->ssid = std::move(seen.ssid);
        if (seen.frequency_mhz) item->frequency_mhz = seen.frequency_mhz;
        if (seen.has_rssi) { item->rssi = seen.rssi; item->has_rssi = true; }
        if (!seen.security.empty()) item->security = std::move(seen.security);
        changed = true;
    }
    if (changed && pineapple_session_) publish_wifi_scan();
}
void BaseViewModel::finish_remote_observations(std::vector<platform::remote_id::Packet>& incoming) {
    const uint32_t now = lv_tick_get();
    bool changed = false;
    for (const auto& packet : incoming) {
        const auto& decoded = packet.record;
        if (fox_target_ == FoxTarget::Aircraft && packet.frequency_mhz == fox_hunt_.frequency_mhz())
            fox_hunt_.observe(mac_text(decoded.mac), static_cast<unsigned>(packet.frequency_mhz),
                              packet.rssi, packet.has_rssi, now);
        auto* record = remote_store_.findByMac(decoded.mac);
        if (!record && decoded.hasUasId) record = remote_store_.findByUasId(decoded.uasId);
        if (!record) record = &remote_store_.observe(decoded.mac, packet.transport,
                                                    decoded.rssi, now);
        else if (std::memcmp(record->mac, decoded.mac, 6) == 0)
            remote_store_.observe(decoded.mac, packet.transport, decoded.rssi, now);
        else {
            std::memcpy(record->mac, decoded.mac, 6);
            record->lastSeenMs = now;
            ++record->packetCount;
            record->rssi = decoded.rssi;
            record->transportMask |= static_cast<uint8_t>(packet.transport);
        }
        merge_remote_record(*record, decoded);
        if (decoded.lastWifiChannel) record->lastWifiChannel = decoded.lastWifiChannel;
        changed = true;
    }
    if (remote_store_.updateLifecycle(now, 15000) || changed) publish_remote();
}
void BaseViewModel::publish_remote() {
    inventory_generation_.set(inventory_generation_.value() + 1);
}

void BaseViewModel::publish_navigation() {
    if (model_.current_page() != model::AppPage::BluetoothAttack) {
        bluetooth_advertise_session_.stop();
        if (bluetooth_raw_hci_session_.active()) {
            bluetooth_raw_hci_session_.stop();
            bluetooth_attack_state_ = BluetoothAttackState::Stopping;
            bluetooth_attack_status_ = "Navigation requested; restoring Bluetooth controller";
        }
    }
    if (model_.current_page() != model::AppPage::BluetoothCapture &&
        (bluetooth_sound_session_.active() || bluetooth_sound_target_stale_)) {
        (void)stop_bluetooth_sound();
        invalidate_bluetooth_sound_target();
    }
    title_subject_.set(model_.app_title());
    dark_mode_subject_.set(model_.dark_mode());
    current_page_subject_.set(page_to_int(model_.current_page()));
}

void BaseViewModel::publish_wifi_scan() {
    const auto text = format::wifi_scan_page(wifi_scan_interface_,
                                             wifi_networks_,
                                             wifi_scan_error_,
                                             wifi_scan_running_,
                                             wifi_scan_details_expanded_,
                                             wifi_scan_detail_index_);
    wifi_scan_subject_.set(text.c_str());
    inventory_generation_.set(inventory_generation_.value() + 1);
}

void BaseViewModel::publish_adapter_detail() {
    std::ostringstream out;
    if (adapters_.empty()) {
        out << "NO WIRELESS ADAPTERS\n"
            << (adapter_error_.empty() ? "No wireless sysfs interfaces detected" : adapter_error_);
        adapter_detail_subject_.set(out.str().c_str());
        return;
    }

    const auto& adapter = adapters_[highlighted_adapter_];
    const bool selected = model_.selected_adapter_id() == adapter.stable_id;
    if (!adapter_details_expanded_) {
        out << "ADAPTER " << (highlighted_adapter_ + 1) << '/' << adapters_.size()
            << (selected ? "  [SELECTED]" : "  [C/ENTER SELECT]") << '\n'
            << adapter.interface_name << "  " << adapter.bus_type << "  " << adapter.operstate << '\n';
        const auto product = format::clip_for_display(adapter.manufacturer +
                                              (adapter.manufacturer.empty() || adapter.product_name.empty() ? "" : " ") +
                                              adapter.product_name,
                                              42);
        if (!product.empty()) out << product << '\n';
        if (!adapter.vendor_id.empty()) out << "USB " << adapter.vendor_id << ':' << adapter.product_id << '\n';
        out << "Driver " << (adapter.driver.empty() ? "unknown" : adapter.driver)
            << "  PHY " << (adapter.phy_name.empty() ? "unknown" : adapter.phy_name) << '\n'
            << "MAC " << (adapter.mac_address.empty() ? "unknown" : screen_mac(adapter.mac_address)) << '\n'
            << "F/X ITEM C/ENTER SELECT\n"
            << "Z/ESC BACK D MORE";
    } else {
        out << "ADAPTER " << (highlighted_adapter_ + 1) << '/' << adapters_.size() << "  DETAILS\n"
            << adapter.interface_name << "  ifindex " << (adapter.ifindex.empty() ? "?" : adapter.ifindex) << '\n'
            << "ID " << (censor_enabled() ? "censored" : format::clip_for_display(adapter.stable_id, 30)) << '\n'
            << "MAC " << (adapter.permanent_mac ? "PERMANENT" : "ASSIGNED") << '\n'
            << "Monitor now " << adapter.monitor_status << "   Capability " << platform::wireless::capability_label(adapter.monitor_mode) << '\n'
            << "Injection " << platform::wireless::capability_label(adapter.injection) << '\n'
            << adapter.capability_note;
    }
    if (!adapter_error_.empty()) out << '\n' << adapter_error_;
    adapter_detail_subject_.set(out.str().c_str());
}

} // namespace viewmodel
