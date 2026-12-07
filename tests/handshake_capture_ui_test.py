#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text()
screen = (ROOT / "src/view/screens/wifi_scan_screen.cpp").read_text()
app = (ROOT / "src/app/app.cpp").read_text()
pcap = (ROOT / "src/platform/pcap_capture.cpp").read_text()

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
assert 'Kernel accepted ' in vm and 'over-air delivery unverified' in vm
assert 'broadcast is not permitted' in screen
assert 'handshake_' in pcap and 'HandshakePacket::Beacon' in pcap and 'HandshakePacket::Eapol' in pcap
assert 'static constexpr uint8_t llc[8]{0xaa,0xaa,0x03,0,0,0,0x88,0x8e}' in pcap
assert 'type != 2 || subtype != 0' in pcap and 'HandshakeCoherence::observe' in pcap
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
assert 'kind == AttackKind::Handshake ? platform::kHandshakeAttackFrames' in vm
assert 'granted_seconds == 120 && granted_frames == platform::kHandshakeAttackFrames' in vm
finish = vm[vm.index("void BaseViewModel::finish_attack_session"):vm.index("void BaseViewModel::update_attack_session") ]
assert 'pcap_capture_.stop()' not in finish and 'pcap_capture_.finalize()' not in finish
assert 'result.capture_result = pcap_capture_.finalize()' in vm
assert vm.index('pcap_capture_.failed()') < vm.index('launch_attack_burst();', vm.index('void BaseViewModel::update_attack_session'))
assert '.pcap.part' not in pcap and 'file.string() + ".part"' in pcap
assert 'O_EXCL | O_CLOEXEC | O_NOFOLLOW' in pcap
assert '::link(temporary.c_str(), final_path.c_str())' in pcap

assert 'handshake_decision(pcap_capture_.failed()' in vm
assert vm.index('handshake_decision(pcap_capture_.failed()') < vm.index('launch_attack_burst();', vm.index('void BaseViewModel::update_attack_session'))
assert 'retrying cleanup' in vm and 'quit_after_attack_' in header

assert 'F/X Station  Esc Stop' in screen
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
assert 'if (handshake_targets_.size() <= 1) return;' in switch_action
assert 'attack_state_ != AttackState::Running' in switch_action
assert 'handshake_switch_pending_ ? handshake_pending_index_ : handshake_active_index_' in switch_action
assert 'apply_handshake_switch()' not in switch_action
apply_switch = vm[vm.index('void BaseViewModel::apply_handshake_switch'):vm.index('void BaseViewModel::show_csa_page')]
for forbidden_reset in ('attack_started_tick_ =', 'attack_granted_seconds_ =',
                        'attack_granted_frames_ =', 'attack_accepted_ =', 'pcap_capture_.start'):
    assert forbidden_reset not in apply_switch
assert 'attack_deauth_targets_ = {target.mac}' in apply_switch
assert 'handshake_station_evidence_' in apply_switch
assert 'session->begin_attack' not in apply_switch and 'pcap_capture_.start' not in apply_switch
burst_result = vm[vm.index('} else if (result.task == AttackTask::Burst)'):vm.index('} else if (result.task == AttackTask::End)')]
assert burst_result.index('attack_accepted_ += accepted') < burst_result.index('apply_handshake_switch()')
update_tail = vm[vm.index('if (attack_state_ == AttackState::Stopping && !attack_job_.valid())'):vm.index('if (attack_kind_ != AttackKind::None)', vm.index('if (attack_state_ == AttackState::Stopping && !attack_job_.valid())'))]
assert update_tail.index('apply_handshake_switch()') < update_tail.index('launch_attack_burst()')
capture_switch = pcap[pcap.index('bool Capture::switch_handshake_target'):pcap.index('std::uint64_t Capture::target_epoch')]
assert 'if (handshake_target_.complete) return false' in capture_switch
assert '++handshake_target_.epoch' in capture_switch and 'handshake_target_.seen_mask = 0' in capture_switch
assert 'handshake_target_.coherence = {}' in capture_switch
assert 'frames_ = 0' not in capture_switch and 'path_' not in capture_switch
packet_commit = pcap[pcap.index('std::lock_guard<std::mutex> lock(data_mutex_);', pcap.index('const auto count = read')):pcap.index('if (++check >= 64)')]
assert packet_commit.index('inspect_handshake_packet') < packet_commit.index('writer.append') < packet_commit.index('coherence.observe')
assert 'completion_station = handshake_target_.station' in packet_commit
assert 'completion_epoch = handshake_target_.epoch' in packet_commit
assert 'HandshakeTargetSummary Capture::handshake_target_summary() const' in pcap
start_worker = vm[vm.index('void BaseViewModel::launch_attack_start'):vm.index('void BaseViewModel::launch_attack_burst')]
assert start_worker.count('pcap_capture_.start(') == 1 and start_worker.count('session->begin_attack(') == 1
stop_request = vm[vm.index('void BaseViewModel::request_attack_stop'):vm.index('void BaseViewModel::finish_attack_session')]
assert stop_request.index('handshake_switch_pending_ = false') < stop_request.index('attack_state_ = AttackState::Stopping')
assert vm.count('handshake_switch_pending_ = false') >= 8
