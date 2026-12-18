#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text()
screen = (ROOT / "src/view/screens/wifi_scan_screen.cpp").read_text()
app = (ROOT / "src/app/app.cpp").read_text()
helper = (ROOT / "src/platform/helpers/monitor-session").read_text()
cmake = (ROOT / "CMakeLists.txt").read_text()
radio = (ROOT / "src/platform/radio_power.cpp").read_text()
monitor_radio = radio[radio.index("MonitorSession::~MonitorSession"):radio.index("GpsSession::~GpsSession")]

for state in ("Starting", "Running", "Pausing", "WaitingRearm", "Rearming",
              "Stopping", "Stopped", "Timeout", "Error"):
    assert f"AttackState::{state}" in vm or f"AttackState::{state}" in header
for text in ("STARTING", "RUNNING", "STOPPING", "STOPPED", "TIMEOUT", "ERROR",
             "s elapsed", "s remaining", "Kernel accepted ",
             "over-air delivery unverified"):
    assert text in vm, text

# Only literal Enter activates an attack review. Right/C still map to Primary elsewhere.
assert "(wifi_view == 18 || wifi_view == 20 || wifi_view == 25)" in app
assert "action == NavigationAction::Primary && key != LV_KEY_ENTER" in app
assert "if (action == NavigationAction::Primary) { view_model_.toggle_wifi_scan_details(); return true; }" in app
assert "(key == LV_KEY_ENTER || key == LV_KEY_RIGHT) ? NavigationAction::Primary" in app

assert "session->begin_attack(300, platform::kMaxAttackFrames)" in vm
assert "session->begin_handshake()" in vm and "session->renew_handshake()" in vm
assert "parse_transmit_reply" in vm
assert "parse_attack_grant" in vm
assert "result.cleanup_reply = session->end_attack()" in vm
assert "Partial kernel transmit " in vm
assert "attack_terminal_state_ = AttackState::Error" in vm
assert "Frame budget exhausted after partial transmit" not in vm
assert "kAttackShutdownMaxMs" in vm and "kMonitorTaskMaxMs" in vm
assert "if (ready != std::future_status::ready) attack_job_.wait();" in vm
assert "if (ready != std::future_status::ready) std::terminate();" not in vm
assert "lv_tick_elaps(attack_last_burst_tick_) < 500" in vm
assert "attack_last_burst_tick_ = attack_started_tick_;" in vm
assert "attack_started_tick_ - 500" not in vm
assert "attack_deauth_targets_ = deauth_plan_.targets" in vm
assert "attack_csa_targets_ = csa_plan_.targets" in vm
assert "Wait for attack to stop before changing adapter" in vm
assert "launch_attack_recovery" in vm and "Monitor helper restarted" in vm
assert ".wait();" not in vm[vm.index("void BaseViewModel::select_highlighted_adapter"):vm.index("void BaseViewModel::toggle_adapter_details")]

assert "Review CSA" in screen and "Review Deauth" in screen
assert "Stopping  Please wait" in screen
assert "sustained 3-round bursts" in screen
assert "MAX_ATTACK_SECONDS = 300" in helper
assert "MAX_ATTACK_WINDOW_FRAMES = 4096" in helper
assert '"""Lifetime-bounded ordinary grants plus explicitly ended handshake arms."""' in helper
assert "MAX_HELPER_ATTACK_FRAMES = 8192" in helper and "lifetime_remaining" in helper
assert 'BEGIN_HANDSHAKE' in helper and 'RENEW_HANDSHAKE' in helper and 'FINISH_HANDSHAKE' in helper
assert 'HANDSHAKE_DEAUTH' in helper and 'Handshake command required' in helper
assert "add_executable(radio_power_transport_test tests/radio_power_transport_test.cpp)" in cmake
assert "add_test(NAME radio_power_transport_test COMMAND radio_power_transport_test)" in cmake
assert "kMonitorStartupTimeoutMs" in monitor_radio and "poll(&ready" in monitor_radio
assert "WNOHANG" in monitor_radio and "SIGTERM" in monitor_radio and "SIGKILL" in monitor_radio
assert "waitpid(child_, &status, 0)" not in monitor_radio
