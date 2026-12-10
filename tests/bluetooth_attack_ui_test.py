#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text()
app = (ROOT / "src/app/app.cpp").read_text()
menu = (ROOT / "src/model/marauder_menu.cpp").read_text()
helper = (ROOT / "src/platform/helpers/bluetooth-advertise-session").read_text()
screen = (ROOT / "src/view/screens/bluetooth_attack_screen.cpp").read_text()
radio = (ROOT / "src/platform/radio_power.cpp").read_text()

show = vm[vm.index("void BaseViewModel::show_bluetooth_swift_pair_page()"):
          vm.index("void BaseViewModel::bluetooth_attack_enter()")]
enter = vm[vm.index("void BaseViewModel::bluetooth_attack_enter()"):
           vm.index("void BaseViewModel::bluetooth_attack_back()")]
update = vm[vm.index("void BaseViewModel::update_bluetooth_attack()"):
            vm.index("std::vector<std::size_t> BaseViewModel::wifi_visible_indices()")]

assert "bluetooth_advertise_session_.start" not in show, "opening the page must not transmit"
assert "BluetoothAttackState::Review" in show
assert "BluetoothAttackState::Armed" in enter
assert enter.index("BluetoothAttackState::Armed") < enter.index("bluetooth_advertise_session_.start")
advertiser = radio[radio.index("BluetoothAdvertiseSession::~BluetoothAdvertiseSession"):
                   radio.index("BluetoothHciSession::~BluetoothHciSession")]
assert "waitpid(child_, &status, WNOHANG)" in advertiser
assert "elapsed > std::chrono::seconds(1)" in advertiser
assert "elapsed > std::chrono::seconds(2)" in advertiser
assert advertiser.index("SIGTERM") < advertiser.index("SIGKILL")
assert 'if (!stopping_) return "Advertising";' in advertiser
assert 'message == "Advertising" && bluetooth_attack_state_ == BluetoothAttackState::Starting' in update
assert "std::chrono::seconds(5)" in update and "std::chrono::seconds(3)" in update
assert "(starting || stopping)" in update
assert "bluetooth_advertise_session_.stop();" in vm[vm.index("void BaseViewModel::bluetooth_attack_back()"):
                                                       vm.index("void BaseViewModel::update_bluetooth_attack()")]
assert "model_.current_page() != model::AppPage::BluetoothAttack" in vm
assert "if (view_model_.current_page() == model::AppPage::BluetoothAttack)" in app
assert "view_model_.bluetooth_attack_back();" in app
assert "view_model_.bluetooth_attack_enter();" in app
assert '"Swift Pair"' in menu and "OpenBluetoothSwiftPair" in menu
assert "RadioRequirement::Bluetooth" in menu
assert "TRANSMITS BLE" in screen and "Authorized isolated testing only" in screen
assert '"Type": dbus.String("broadcast")' in helper
assert 'dbus.UInt16(0x0006)' in helper
assert '"Timeout"' not in helper
assert "reply_handler=registered" in helper and "error_handler=register_failed" in helper
assert "GLib.timeout_add" not in helper
assert "ActiveInstances" in helper and "SupportedInstances" in helper
assert "Discovering" in helper
assert "UnregisterAdvertisement" in helper
assert "IO_HUP" in helper and "SIGTERM" in helper
assert "adapter_stable_id(adapter, sys_class) != expected_id" in helper
assert "BluetoothAdvertiseSession bluetooth_advertise_session_" in header
print("Bluetooth attack lifecycle contracts passed")
