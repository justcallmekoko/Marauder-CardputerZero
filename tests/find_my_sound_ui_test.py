#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / "src/viewmodel/base_viewmodel.cpp").read_text()
header = (ROOT / "src/viewmodel/base_viewmodel.h").read_text()
screen = (ROOT / "src/view/screens/bluetooth_capture_screen.cpp").read_text()
menu = (ROOT / "src/model/marauder_menu.cpp").read_text()
app = (ROOT / "src/app/app.cpp").read_text()
radio = (ROOT / "src/platform/radio_power.cpp").read_text()
helper = (ROOT / "src/platform/helpers/bluetooth-findmy-sound").read_text()
package = (ROOT / "cmake/cm0-package.cmake").read_text()

show = vm[vm.index("void BaseViewModel::show_find_my_sound_page()"):
          vm.index("std::vector<std::size_t> BaseViewModel::bluetooth_adapter_indices()")]
select = vm[vm.index("void BaseViewModel::bluetooth_select()"):
            vm.index("void BaseViewModel::bluetooth_back()")]
back = vm[vm.index("void BaseViewModel::bluetooth_back()"):
          vm.index("void BaseViewModel::update_bluetooth_sound()")]
restart = vm[vm.index("void BaseViewModel::bluetooth_restart_scan()"):
             vm.index("void BaseViewModel::bluetooth_toggle_builder()")]

assert "bluetooth_sound_session_.start" not in show, "opening Find My Sound must not connect or write"
assert "Kind::FindMy" in show
assert '"Find My Sound"' in menu and "OpenBluetoothFindMySound" in menu
assert "OpenBluetoothFindMySound" in app
assert '"Play sound"' in screen and '"GATT"' in screen
assert "bluetooth_action_count()" in screen and "bluetooth_action_count() const" in vm
assert "bluetooth_view_ == 6" in select
assert select.index("bluetooth_view_ == 6") < select.index("bluetooth_sound_session_.start")
assert "BluetoothSoundState::Review" in select and "Press Enter to play sound" in select
assert "Kind::FindMy" in select and "address_type" in select
result_branch = select[select.index("BluetoothSoundState::Finished"):
                       select.index("const auto* selected = bluetooth_selected()")]
assert "bluetooth_view_ = 2" in result_branch
assert "bluetooth_action_record_ = static_cast<std::size_t>(-1)" in result_branch
assert "bluetooth_restart_scan();" in result_branch
assert restart.index("bluetooth_devices_.clear()") < restart.index("bluetooth_start_stop()")
assert "bluetooth_seen_.clear()" in restart
assert restart.index("bluetooth_action_record_") < restart.index("bluetooth_start_stop()")
assert select.index("const std::string adapter_name") < select.index("bluetooth_session_.stop()")
assert select.index("const std::string target_address") < select.index("bluetooth_session_.stop()")
assert select.index("bluetooth_session_.stop()") < select.index("bluetooth_sound_session_.start")
assert select.index("bluetooth_hci_session_.stop()") < select.index("bluetooth_sound_session_.start")
assert "Active BLE connection" in screen
assert "Use only on a tracker you own or are authorized to locate" in screen
assert "Enter Confirm / Esc Cancel" in screen
assert "Enter Rescan  Esc Back" in screen and "Enter Retry" not in screen
assert '"\\n" + vm.bluetooth_sound_status()' in screen
assert '"FIND MY SOUND FAILED"' in screen
assert "bluetooth_sound_session_.stop();" in back
assert "bluetooth_sound_session_.stop();" in vm[vm.index("BaseViewModel::~BaseViewModel"):
                                                    vm.index("lv_subject_t* BaseViewModel::title_subject")]
assert "model_.current_page() != model::AppPage::BluetoothCapture" in vm
assert "bluetooth_view_ != 6" in vm
assert "std::chrono::seconds(55)" in vm
assert 'message.compare(0, 9, "Accepted ")' in vm
assert 'message.compare(0, 10, "Submitted ")' in vm
assert "AirTag disconnected as expected" in vm
assert "playback not verified" in vm
assert "/usr/lib/marauder/bluetooth-findmy-sound" in radio
assert "waitpid(child_, &status, WNOHANG)" in radio
assert "SIGTERM" in radio and "SIGKILL" in radio
assert "bluetooth-findmy-sound" in package
assert "org.bluez.Device1" in helper and "device.Connect(" in helper and "reply_handler=ok" in helper
assert "DBusGMainLoop(set_as_default=True)" in helper
assert "expected_airtag_disconnect" in helper
assert "org.bluez.Error.Failed" in helper and "org.bluez.Error.NotConnected" in helper
assert '"org.freedesktop.DBus.Error.NoReply"' not in helper[helper.index("def expected_airtag_disconnect"):
                                                               helper.index("write_error = wait_async")]
assert "AirTag command submitted; tracker disconnected" in helper
assert "device.Disconnect(" in helper
assert "ServicesResolved" in helper and "already connected" in helper
assert "WriteValue" in helper and '"type": dbus.String("request")' in helper
assert "Pair(" not in helper and "Trusted" not in helper and "Bonded" not in helper
assert "adapter_stable_id(adapter) != expected_id" in helper
assert "AIRTAG_BEEP_COMMAND" not in helper  # command is an exact local byte template, not arbitrary input
assert "bytes((0xaf,))" in helper
assert "bytes((0x01, 0x00, 0x03))" in helper
assert "bytes((0x00, 0x03))" in helper
assert "BluetoothFindMySoundSession bluetooth_sound_session_" in header
print("Find My Sound UI contracts passed")
