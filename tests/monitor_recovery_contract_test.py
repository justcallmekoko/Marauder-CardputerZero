#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text()
radio = (ROOT / "src/platform/radio_power.cpp").read_text()
helper = (ROOT / "src/platform/helpers/monitor-session").read_text()


def body(signature, next_signature):
    start = vm.index(signature)
    end = vm.index(next_signature, start)
    return vm[start:end]

reconcile = body("std::string BaseViewModel::reconcile_selected_monitor()", "std::string BaseViewModel::tune_monitor_recoverable")
assert "platform::wireless::enumerate_identity()" in reconcile
assert "adapter.stable_id == selected_id" in reconcile
assert 'found->monitor_status != "On"' in reconcile
assert "monitor_recovery_gate" in reconcile
assert "monitor_identity(live, true)" in reconcile
assert "wifi_scan_running_" in reconcile and "pcap_capture_.active()" in reconcile
apply_result = body("void BaseViewModel::apply_pending_monitor_reconcile()", "std::string BaseViewModel::reconcile_selected_monitor()")
assert "wifi_frequencies_ = updated->frequencies" in apply_result
assert "pending_monitor_reconcile_" in apply_result
assert "clear_stale_monitor_owner(selected_id)" in reconcile

tune = body("std::string BaseViewModel::tune_monitor_recoverable", "std::string BaseViewModel::traffic_warning")
assert tune.count("session.tune(mhz)") == 2
assert "recoverable_control_failure(reply)" in tune

capture = body("platform::MonitorCaptureResult BaseViewModel::acquire_monitor_capture", "bool BaseViewModel::is_dark_mode")
assert capture.count("session.capture()") == 2
assert "if (!result.recoverable)" in capture

attack_start = body("void BaseViewModel::launch_attack_start", "void BaseViewModel::launch_attack_burst")
attack_burst = body("void BaseViewModel::launch_attack_burst", "void BaseViewModel::launch_attack_end")
assert "tune_monitor_recoverable" not in attack_start + attack_burst
assert "acquire_monitor_capture" not in attack_start + attack_burst
assert attack_burst.count("session->deauthenticate(") == 1
assert attack_burst.count("session->handshake_deauthenticate(") == 1
assert attack_burst.count("channel_switch(") == 1

restore = vm[vm.index("const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8)"):vm.index("BaseViewModel::~BaseViewModel")]
assert "attempt < 3" in restore and restore.count("enumerate_identity()") >= 2
assert "populate_monitor_capabilities(*live)" in restore
assert "live->frequencies.empty()" not in restore  # helper owns the usable-frequency gate
assert "discovery_errors" in restore and "discovered" in restore
assert "PHY query returned no usable frequencies" in restore
assert "MonitorRestoreResult" in header and "MonitorJobResult" in header
assert "monitor_generation_current" in vm
traffic_gate = header[header.index("bool traffic_can_tune() const"):header.index("unsigned pcap_pinned_frequency() const")]
assert "collection_warning" not in traffic_gate
assert "waitpid(child_, &status, WNOHANG)" in radio
assert "MSG_CTRUNC | MSG_TRUNC" in radio and "received.size() != 1" in radio
assert "expected_ifindex" in helper and "expected_phy" in helper and "recovery_only" in helper
assert 'current[1] != "monitor"' in helper
print("monitor recovery source contracts passed")
