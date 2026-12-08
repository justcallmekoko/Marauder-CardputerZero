#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text(encoding="utf-8")
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text(encoding="utf-8")
screen = (ROOT / "src/view/screens/wifi_scan_screen.cpp").read_text(encoding="utf-8")
screen_header = (ROOT / "src/view/screens/wifi_scan_screen.h").read_text(encoding="utf-8")
app = (ROOT / "src/app/app.cpp").read_text(encoding="utf-8")
pcap = (ROOT / "src/platform/pcap_capture.cpp").read_text(encoding="utf-8")

assert 'ApOperation::Handshake) ? "Capture handshake"' in screen
assert 'ap_operation(ApOperation::Count)' in screen
assert 'static_cast<std::size_t>(ApOperation::Count)' in vm
assert 'static_cast<std::size_t>(ApOperation::Handshake)) open_handshake_targets()' in vm
assert 'Information, Clients, Traffic, Deauth, Csa, Handshake, Pcap, Fox, EvilPortal, Count' in header
assert 'ApOperation::EvilPortal' in vm
assert 'wifi_view == 18 || wifi_view == 20 || wifi_view == 25' in app
assert 'action == NavigationAction::Primary && key != LV_KEY_ENTER' in app
assert 'attack_kind_ = AttackKind::Handshake' in vm
assert 'attack_granted_seconds_ = 120' in vm
assert 'Scope::Handshake' in vm and 'handshake_station_' in vm
assert 'if (wifi_scan_running_) stop_wifi_capture()' in vm
assert 'pcap_capture_.handshake_complete()' in vm
assert 'Coherent M1-M4 handshake captured' in vm
assert 'M1 ' in screen and 'M2 ' in screen and 'M3 ' in screen and 'M4 ' in screen

# Mode 25 is a dedicated, bounded dashboard rather than the generic multiline message.
assert 'struct HandshakeDashboard' in screen_header and 'render_handshake_dashboard' in screen_header
assert 'lv_obj_set_size(handshake_.root, 320, 124)' in screen
assert 'handshake_.identity = dashboard_label(handshake_.root, 8, 2, 220, 17, 14)' in screen
assert 'handshake_.state = badge(236, 2, 76, 18, 10)' in screen
assert 'handshake_.ap_node = badge(8, 34, 106, 20, 10)' in screen
assert 'handshake_.station_node = badge(138, 34, 174, 20, 10)' in screen
assert 'handshake_.message_nodes[i] = badge(8 + static_cast<int>(i) * 40, 59, 36, 20, 10)' in screen
assert 'handshake_.pmkid = badge(174, 59, 138, 20, 10)' in screen
assert 'handshake_.status = dashboard_label(handshake_.root, 8, 107, 304, 13, 10)' in screen
dashboard_builder = screen[screen.index('auto dashboard_label ='):screen.index('handshake_.identity =')]
assert 'LV_LABEL_LONG_DOT' not in dashboard_builder
assert 'auto* obj = label(parent, x, y, width, size)' in dashboard_builder  # shared CLIP mode
# Dashboard labels use the loaded standard font; private-use LVGL symbols can
# deadlock the FreeType render worker on the physical ARM64 stack.
render_dashboard_source = screen[screen.index('void WifiScanScreen::render_handshake_dashboard()'):
                                 screen.index('void WifiScanScreen::render()')]
assert 'LV_SYMBOL_' not in render_dashboard_source
assert 'std::string(pmkid_seen ? "YES" : "--")' in render_dashboard_source
assert 'vm.screen_ssid(vm.handshake_ap_ssid())' in render_dashboard_source
assert 'viewmodel::format::escape_bytes_for_display(vm.handshake_message())' in render_dashboard_source
assert 'viewmodel::format::escape_bytes_for_display(vm.screen_name(vm.handshake_ap_security()))' in render_dashboard_source
assert 'vm.screen_name(vm.handshake_station_vendor()))' in render_dashboard_source
assert 'viewmodel::format::escape_bytes_for_display(vm.handshake_pcap_name())' in render_dashboard_source

# State, palette, evidence and count bindings visibly drive the dashboard.
for state in ('REVIEW', 'CAPTURING', 'PAUSED', 'COMPLETE', 'SAVED', 'ERROR'):
    assert f'"{state}"' in screen
assert 'view::palette(vm.is_dark_mode())' in screen
assert 'frame_color(platform::wireless::FrameKind::Eapol)' in screen
assert 'frame_color(platform::wireless::FrameKind::Beacon)' in screen
assert 'const bool seen = (mask & (1u << i)) != 0' in screen
assert 'summary.target_complete && seen ? LV_OPA_COVER' in screen
render_dashboard = screen[screen.index('void WifiScanScreen::render_handshake_dashboard()'):
                          screen.index('void WifiScanScreen::render()')]
assert render_dashboard.index('else if (vm.handshake_running())') < render_dashboard.index('else if (summary.complete)')
assert 'lv_obj_set_style_text_color(handshake_.state, colors.text' in render_dashboard
assert 'lv_obj_set_style_text_color(handshake_.pmkid, colors.text' in render_dashboard
assert 'lv_obj_set_style_text_color(handshake_.counters[i], colors.text' in render_dashboard
assert 'vm.is_dark_mode() ? colors.background : colors.text' in render_dashboard
assert 'const bool pmkid_seen = pmkid_frames > 0' in screen
assert 'const auto pmkid_frames = summary.pmkid_frames' in screen
assert '"AP EAPOL  " + std::to_string(summary.eapol_frames)' in screen
assert '"AP COMPLETE " + vm.screen_mac(summary.completion_station)' in screen
assert '"BEACON  " + std::to_string(summary.beacons)' in screen
assert '"PCAP  " + std::to_string(summary.frames)' in screen

# Dedicated mode hides all generic widgets and retains the established fixed footer guide.
mode25_start = screen.index('if (handshake_confirm) {', screen.index('void WifiScanScreen::render()'))
mode25 = screen[mode25_start:screen.index('lv_obj_add_flag(handshake_.root, LV_OBJ_FLAG_HIDDEN)', mode25_start)]
assert '{title_, channel_, builder_, count_, message_}' in mode25
assert 'for (auto& row : rows_) lv_obj_add_flag(row.box, LV_OBJ_FLAG_HIDDEN)' in mode25
assert 'render_handshake_dashboard()' in mode25 and 'return;' in mode25
for guide in ('Enter Back  Esc AP', 'Press Enter to re-arm • Esc Stop',
              'F/X Focus  Esc Stop', 'Enter Start  Esc Target'):
    assert guide in mode25
assert 'accepted total ' in vm and 'over-air delivery unverified' in vm
assert 'DEAUTH PAUSED • CAPTURING' in vm
assert 'Press Enter to re-arm • Esc Stop' in vm and 'Press Enter to re-arm • Esc Stop' in screen
assert 'AttackState::WaitingRearm' in vm and 'AttackState::Rearming' in vm
assert 'Broadcast to all clients' in screen and 'Use selected stations' in screen
assert 'BROADCAST: ALL AP CLIENTS MAY DISCONNECT' in render_dashboard_source
assert 'handshake_' in pcap and 'HandshakePacket::Beacon' in pcap and 'HandshakePacket::Eapol' in pcap
assert 'static constexpr uint8_t llc[8]{0xaa,0xaa,0x03,0,0,0,0x88,0x8e}' in pcap
assert 'subtype != 0 && subtype != 8' in pcap and 'payload_offset += 2' in pcap
assert 'qos & 0x0080' in pcap and 'HandshakeCoherence::observe' in pcap
assert 'parse_key_data' in pcap and 'handshake_frame.pmkid' in pcap
assert 'wifi_view_ == 25 && attack_kind_ == AttackKind::Handshake' in vm
assert 'wifi_view_ = handshake_finished_ ? 4 : 24' in vm
assert 'for (auto target : ap.clients)' in vm
assert 'std::vector<platform::wireless::WifiNetwork::Client> handshake_targets_' in header

open_targets = vm[vm.index("void BaseViewModel::open_handshake_targets()"):vm.index("void BaseViewModel::prepare_handshake(")]
assert open_targets.index("stop_wifi_capture()") < open_targets.index("for (auto target : ap.clients)")
prepare = vm[vm.index("void BaseViewModel::prepare_handshake("):vm.index("void BaseViewModel::execute_handshake()")]
assert "wifi_networks_[wifi_scan_detail_index_]" not in prepare
assert "std::replace(status.begin(), status.end(), '\\n', ' ')" in screen
assert 'bounded(status, 90)' in screen
assert 'PCAP durable sync failed' in pcap and 'PCAP directory sync failed' in pcap
assert pcap.index('std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);', pcap.index('std::string Capture::take_error')) < pcap.index('failed_.exchange(false)', pcap.index('std::string Capture::take_error'))

assert 'kHandshakeAttackFrames = 1440' in (ROOT / "src/platform/radio_power.h").read_text()
assert 'session->begin_handshake()' in vm
assert 'granted_seconds == 120 && granted_frames == platform::kHandshakeAttackFrames' in vm
finish = vm[vm.index("void BaseViewModel::finish_attack_session"):vm.index("void BaseViewModel::update_attack_session") ]
assert 'pcap_capture_.stop()' not in finish and 'pcap_capture_.finalize()' not in finish
assert 'result.capture_result = pcap_capture_.finalize()' in vm
assert vm.index('pcap_capture_.failed()') < vm.index('launch_attack_burst();', vm.index('void BaseViewModel::update_attack_session'))
assert '.pcap.part' not in pcap and 'file.string() + ".part"' in pcap
assert 'O_EXCL | O_CLOEXEC | O_NOFOLLOW' in pcap
assert '::link(temporary.c_str(), committed_path.c_str())' in pcap

assert 'handshake_decision(pcap_capture_.failed()' in vm
assert vm.index('handshake_decision(pcap_capture_.failed()') < vm.index('launch_attack_burst();', vm.index('void BaseViewModel::update_attack_session'))
decision = pcap[pcap.index('HandshakeDecision handshake_decision'):pcap.index('std::vector<FileInfo> list_files')]
assert 'elapsed_seconds >= limit_seconds' not in decision
assert 'retrying cleanup' in vm and 'quit_after_attack_' in header

assert 'F/X Focus  Esc Stop' in screen
assert 'handshake_target_ordinal()' in screen and 'handshake_target_total()' in screen
assert 'const auto target_summary = vm.handshake_target_summary()' in screen
assert 'TARGET ' in screen and 'handshake_target_total() > 1' in screen
assert 'request_handshake_switch(-1)' in vm and 'request_handshake_switch(1)' in vm
assert 'SWITCHING -> ' in vm
assert 'pcap_capture_.switch_handshake_target(target.mac)' in vm
assert 'handshake_completed_station_ = target.completion_station' in vm
assert 'Coherent M1-M4 handshake captured for ' in vm
assert "handshake_switch_pending_ = false;\n    attack_state_ = AttackState::Stopping" in vm
assert 'seen_stations.insert(target.mac).second' in vm and 'valid_unicast_mac(target.mac)' in vm

switch_action = vm[vm.index('void BaseViewModel::request_handshake_switch'):vm.index('void BaseViewModel::apply_handshake_switch')]
assert 'if (handshake_session_targets_.size() <= 1) return;' in switch_action
assert 'AttackState::WaitingRearm' in switch_action
assert 'handshake_switch_pending_ ? handshake_pending_index_ : handshake_active_index_' in switch_action
assert 'attack_state_ == AttackState::WaitingRearm && !attack_job_.valid()' in switch_action
assert 'apply_handshake_switch()' in switch_action
apply_switch = vm[vm.index('void BaseViewModel::apply_handshake_switch'):vm.index('void BaseViewModel::show_csa_page')]
for forbidden_reset in ('attack_started_tick_ =', 'attack_granted_seconds_ =',
                        'attack_granted_frames_ =', 'attack_accepted_ =', 'pcap_capture_.start'):
    assert forbidden_reset not in apply_switch
assert 'attack_target_index_ = target_index' in apply_switch
assert 'handshake_station_evidence_' in apply_switch
assert 'session->begin_attack' not in apply_switch and 'pcap_capture_.start' not in apply_switch
burst_result = vm[vm.index('} else if (result.task == AttackTask::Burst)'):vm.index('} else if (result.task == AttackTask::End)')]
assert burst_result.index('attack_accepted_ += accepted') < burst_result.index('apply_handshake_switch()')
update_tail = vm[vm.index('if (attack_state_ == AttackState::Stopping && !attack_job_.valid())'):vm.index('if (attack_kind_ != AttackKind::None)', vm.index('if (attack_state_ == AttackState::Stopping && !attack_job_.valid())'))]
assert update_tail.index('apply_handshake_switch()') < update_tail.index('launch_attack_burst()')
capture_switch = pcap[pcap.index('bool Capture::switch_handshake_target'):pcap.index('std::uint64_t Capture::target_epoch')]
assert 'if (handshake_target_.complete) return false' in capture_switch
assert '++handshake_target_.epoch' in capture_switch
assert 'handshake_stations_.clear()' not in capture_switch
assert 'frames_ = 0' not in capture_switch and 'path_' not in capture_switch
packet_commit = pcap[pcap.index('std::lock_guard<std::mutex> lock(data_mutex_);', pcap.index('const auto count = read')):pcap.index('if (++check >= 64)')]
assert packet_commit.index('inspect_handshake_packet') < packet_commit.index('writer.append') < packet_commit.index('coherence.observe')
assert 'completion_station = handshake_frame.station' in packet_commit
assert 'completion_epoch = handshake_frame.station == handshake_target_.station' in packet_commit
assert 'handshake_stations_[handshake_frame.station]' in packet_commit
assert 'HandshakeTargetSummary Capture::handshake_target_summary() const' in pcap
start_worker = vm[vm.index('void BaseViewModel::launch_attack_start'):vm.index('void BaseViewModel::launch_handshake_rearm')]
assert start_worker.count('pcap_capture_.start(') == 1 and start_worker.count('session->begin_attack(') == 1
stop_request = vm[vm.index('void BaseViewModel::request_attack_stop'):vm.index('void BaseViewModel::finish_attack_session')]
assert stop_request.index('handshake_switch_pending_ = false') < stop_request.index('attack_state_ = AttackState::Stopping')
assert vm.count('handshake_switch_pending_ = false') >= 8

rearm = vm[vm.index('void BaseViewModel::launch_handshake_rearm'):vm.index('void BaseViewModel::launch_attack_burst')]
assert 'attack_state_ != AttackState::WaitingRearm' in rearm
assert 'session->renew_handshake()' in rearm
assert 'pcap_capture_.start' not in rearm and 'reset_summary' not in rearm
assert 'attack_accepted_ = 0' not in rearm and 'handshake_station_' not in rearm
assert 'session->finish_handshake()' in rearm and 'Invalid handshake attack grant' in rearm
pause_end = vm[vm.index('void BaseViewModel::launch_handshake_pause_end'):vm.index('void BaseViewModel::launch_attack_end')]
assert pause_end.count('session->end_attack()') == 1
assert 'pcap_capture_.finalize' not in pause_end and 'pcap_capture_.stop' not in pause_end
assert 'session->finish_handshake() : session->end_attack()' in vm
assert 'handshake_grant_active_ = false' in vm
assert 'attack_arm_accepted_ = 0' in vm
assert vm.count('attack_accepted_ = 0') == 3  # deauth, handshake, CSA session starts only
assert 'if (result.task == AttackTask::Rearm) attack_arm_accepted_ = 0' in vm
assert 'attack_arm_accepted_ >= attack_granted_frames_' in vm
assert 'Per-arm time budget exhausted' in vm and 'Per-arm frame budget exhausted' in vm
assert 'session->begin_handshake()' in vm
assert 'Attack window expired' in vm
assert 'session->handshake_deauthenticate' in vm
assert 'kHandshakeArmDeadlineMarginMs' in vm
assert 'handshake_arm_deadline_safe' in vm
burst_result = vm[vm.index('} else if (result.task == AttackTask::Burst)'):vm.index('} else if (result.task == AttackTask::PauseEnd)')]
expired = burst_result.index('result.reply == "Attack window expired"')
assert expired < burst_result.index('request_handshake_pause', expired)
assert expired < burst_result.index('attack_reply_poisoned', expired)
assert 'result.task == AttackTask::PauseEnd' in vm
assert 'attack_state_ = AttackState::WaitingRearm' in vm
assert 'attack_state_ == AttackState::WaitingRearm && !attack_job_.valid()' in vm
assert 'result.session_epoch != attack_session_epoch_' in vm
assert 'Stale attack result rejected' in vm
assert '(wifi_view == 18 || wifi_view == 20 || wifi_view == 25)' in app
assert 'action == NavigationAction::Primary && key != LV_KEY_ENTER' in app
