#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Production integration contracts for the guarded Apple Juice UI workflow."""
from pathlib import Path
import json

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text()
app = (ROOT / "src/app/app.cpp").read_text()
menu = (ROOT / "src/model/marauder_menu.cpp").read_text()
screen = (ROOT / "src/view/screens/bluetooth_attack_screen.cpp").read_text()
raw = (ROOT / "src/platform/raw_hci_advertising.cpp").read_text()
raw_header = (ROOT / "src/platform/raw_hci_advertising.h").read_text()
radio = (ROOT / "src/platform/radio_power.cpp").read_text()
helper = (ROOT / "src/platform/helpers/raw-hci-advertise-session").read_text()
cmake = (ROOT / "CMakeLists.txt").read_text()
package = (ROOT / "cmake/cm0-package.cmake").read_text()
sudoers = (ROOT / "packaging/marauder-monitor.sudoers").read_text()
postinst = (ROOT / "packaging/postinst").read_text()
manifest = json.loads((ROOT / "app-builder.json").read_text())

show = vm[vm.index("void BaseViewModel::show_bluetooth_apple_juice_page()"):
          vm.index("void BaseViewModel::bluetooth_attack_enter()")]
enter = vm[vm.index("void BaseViewModel::bluetooth_attack_enter()"):
           vm.index("void BaseViewModel::bluetooth_attack_back()")]
back = vm[vm.index("void BaseViewModel::bluetooth_attack_back()"):
          vm.index("void BaseViewModel::update_bluetooth_attack()")]
update = vm[vm.index("void BaseViewModel::update_bluetooth_attack()"):
            vm.index("std::vector<std::size_t> BaseViewModel::wifi_visible_indices()")]
selection = vm[vm.index("const platform::RadioDevice* BaseViewModel::raw_hci_bluetooth_radio()"):
               vm.index("void BaseViewModel::show_bluetooth_adapters_page()")]
shutdown = vm[vm.index("void BaseViewModel::request_quit()"):
              vm.index("void BaseViewModel::wifi_scan_timer_cb")]
navigation = vm[vm.index("void BaseViewModel::publish_navigation()"):
                vm.index("void BaseViewModel::publish_wifi_scan()")]
destructor = vm[vm.index("BaseViewModel::~BaseViewModel()"):
                vm.index("lv_subject_t* BaseViewModel::title_subject()")]

# Opening the menu item is review-only and does not start either advertising backend.
assert "start_apple_juice" not in show
assert "bluetooth_advertise_session_.start" not in show
assert "BluetoothAttackState::Review" in show
assert 'bluetooth_attack_name_ = "No packets transmitted"' in show
assert "stop_wifi_capture" not in show and "wifi_" not in show

# A first Enter only arms; a separate Enter reaches the fixed typed start call.
arm = enter.index("BluetoothAttackState::Armed")
start = enter.index("bluetooth_raw_hci_session_.start_apple_juice")
assert arm < start
assert "if (bluetooth_attack_state_ == BluetoothAttackState::Review)" in enter
assert "radio->name, radio->id, seed, 60, 30, 1000" in enter
assert "radio->id != model_.selected_bluetooth_id()" in enter
assert "if (key == LV_KEY_ENTER) view_model_.bluetooth_attack_enter();" in app

# The selected stable identity is exact, may be reviewed only while powered off,
# and no fallback, auto-selection, or adapter switching exists in the raw path.
assert 'item.kind == "Bluetooth" && item.id == saved' in selection
assert 'radio->state != "Off"' in selection
assert "set_selected_bluetooth_id" not in selection
assert "bluetooth_adapter_indices" not in show
assert "collection_bluetooth_radio()" not in show
assert "raw_hci_bluetooth_radio()" in show

# Enter, Esc, navigation, application shutdown, and parent destruction cancel.
assert "bluetooth_raw_hci_session_.stop();" in enter
assert "bluetooth_raw_hci_session_.stop();" in back
assert "view_model_.bluetooth_attack_back();" in app
assert "key == LV_KEY_ESC" in app
assert "bluetooth_raw_hci_session_.stop();" in navigation
assert "bluetooth_raw_hci_session_.stop();" in shutdown
assert "quit_after_bluetooth_attack_ = true" in shutdown
assert "bluetooth_raw_hci_session_.stop();" in destructor

# Progress and all terminal restoration outcomes remain explicit in UI state.
for text in (
    "restoration verified",
    "restoration not verified", "Helper failed; Bluetooth controller restoration verified",
):
    assert text in update, text
assert "bluetooth_raw_hci_session_.restored()" in update
assert "raw_hci_event_state(bluetooth_attack_state_, update.kind)" in update
assert "RawHciPollKind::Progress" in update
assert "stop_latched && buffered_activity" in update
assert "RawHciPollKind::ExpectedStop" in update
assert "raw_hci_finished_state(restored, bluetooth_attack_failed_)" in update
assert "bluetooth_attack_rotation_ = update.current" in update
assert "bluetooth_attack_address_ = update.address" in update
assert "bluetooth_attack_payload_type_" in update
assert "bluetooth_attack_profile()" in screen
assert "bluetooth_attack_limits()" in screen
assert "TRANSMITS BLE" in screen
assert "build_apple_juice(content)" in screen
assert "bluetooth_attack_rotation()" in screen
assert "bluetooth_attack_payload_type()" in screen
assert "lv_bar_set_value(progress_" in screen

# Helper/parent identity checks and the process-wide BlueZ/raw-HCI lease remain wired.
assert helper.count('adapter_stable_id(request["adapter"]) != request["stable_id"]') >= 2
assert "Bluetooth adapter identity changed" in helper
assert "BluetoothAdapterLease adapter_lease_" in raw_header
assert radio.count("adapter_lease_.acquire(stable_id)") >= 2
assert "adapter_lease_.acquire(stable_id)" in raw

# Runtime install path, command shape, lock directory, and sudo policy agree.
assert "src/platform/helpers/raw-hci-advertise-session" in package
assert 'char helper[] = "/usr/lib/marauder/raw-hci-advertise-session"' in raw
assert "/usr/lib/marauder/raw-hci-advertise-session apple-juice hci[0-9]*" in sudoers
assert "/run/lock/marauder-bluetooth" in postinst
assert "raw_hci_attack_ui_test" in cmake

# The package manifest must carry the same app version as CMake.
assert f'VERSION {manifest["version"]}' in cmake
assert '"Apple Juice"' in menu and "OpenBluetoothAppleJuice" in menu
assert "RadioRequirement::None" in menu[menu.index('"Apple Juice"') - 350:menu.index('"Apple Juice"') + 250]

print("Raw HCI Apple Juice UI lifecycle contracts passed")
