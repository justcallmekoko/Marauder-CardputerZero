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
ci = (ROOT / ".github/workflows/ci.yml").read_text()
cmake = (ROOT / "CMakeLists.txt").read_text()

show_page = vm[vm.index("void BaseViewModel::show_bluetooth_page("):
               vm.index("void BaseViewModel::show_find_my_sound_page()")]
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
assert restart.index("invalidate_bluetooth_sound_target()") < restart.index("bluetooth_start_stop()")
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
stop_outcome = vm[vm.index("BaseViewModel::BluetoothSoundStopOutcome BaseViewModel::stop_bluetooth_sound"):
                  vm.index("void BaseViewModel::update_bluetooth_sound()")]
invalidate = vm[vm.index("void BaseViewModel::invalidate_bluetooth_sound_target()"):
                vm.index("void BaseViewModel::bluetooth_toggle_builder()")]
publish = vm[vm.index("void BaseViewModel::publish_navigation()"):
             vm.index("void BaseViewModel::publish_wifi_scan()")]
toggle = vm[vm.index("void BaseViewModel::toggle_page()"):
            vm.index("const char* BaseViewModel::marauder_menu_title()")]
assert "stop_bluetooth_sound()" in back
assert "BluetoothSoundStopOutcome::Accepted" in back and "BluetoothSoundStopOutcome::Error" in back
assert "bluetooth_sound_target_stale_" in back and "bluetooth_restart_scan();" in back
assert back.index("bluetooth_sound_target_stale_") < back.index("bluetooth_view_ = 3")
assert "const auto final = bluetooth_sound_session_.stop()" in stop_outcome
assert "apply_bluetooth_sound_accepted(final)" in stop_outcome
assert "preserve_findmy_stop_status(final)" in stop_outcome
assert "findmy_cancel_status(final, timed_out)" in stop_outcome
assert vm.count("bluetooth_sound_session_.stop()") == 2  # destructor and centralized consumer only
assert "(void)bluetooth_sound_session_.stop();" in vm[vm.index("BaseViewModel::~BaseViewModel"):
                                                        vm.index("lv_subject_t* BaseViewModel::title_subject")]
assert "stop_bluetooth_sound()" in show_page
assert "invalidate_bluetooth_sound_target()" in show_page
assert show_page.index("invalidate_bluetooth_sound_target()") < show_page.index("const bool collected")
assert "bluetooth_sound_state_ = BluetoothSoundState::Review" not in show_page
assert "stop_bluetooth_sound()" in publish and "invalidate_bluetooth_sound_target()" in publish
assert "bluetooth_sound_target_stale_" in publish
assert "model_.toggle_page(); publish_navigation();" in toggle
for field in ("bluetooth_devices_.clear()", "bluetooth_index_.clear()",
              "bluetooth_feed_.clear()", "bluetooth_seen_.clear()",
              "bluetooth_action_record_ = static_cast<std::size_t>(-1)",
              "bluetooth_sound_target_stale_ = false"):
    assert field in invalidate
assert "model_.current_page() != model::AppPage::BluetoothCapture" in vm
assert "bluetooth_view_ != 6" in vm
assert "std::chrono::seconds(55)" in vm
accepted = vm[vm.index("bool BaseViewModel::apply_bluetooth_sound_accepted"):
              vm.index("void BaseViewModel::update_bluetooth_sound()")]
assert "platform::is_findmy_accepted_status(status)" in accepted
assert "BluetoothSoundState::Finished" in accepted
assert "status.substr(9)" in accepted
assert "playback not verified" in accepted
assert 'message.compare(0, 10, "Submitted ")' in vm
assert "AirTag disconnected as expected" in vm
assert "playback not verified" in vm
assert "/usr/lib/marauder/bluetooth-findmy-sound" in radio
assert "waitpid(child_, &status, WNOHANG)" in radio
assert "SIGTERM" in radio and "SIGKILL" in radio
assert "bluetooth-findmy-sound" in package
assert "python3-pexpect" in package
assert "python3-pexpect" in ci
assert "org.bluez.Device1" in helper and "device.Connect(" in helper and "reply_handler=ok" in helper
assert "DBusGMainLoop(set_as_default=True)" in helper
assert 'GATTTOOL = "/usr/bin/gatttool"' in helper
assert "pexpect_module.spawn(" in helper and "shell=True" not in helper
assert 'child.sendline("connect")' in helper
assert "interactive prompt unavailable" not in helper
assert "prompt = re.compile" not in helper
assert 'child, "primary", PRIMARY_ROW' in helper
assert '"characteristics %04x %04x" % (service_start, service_end)' in helper
assert 'child.sendline("sec-level")' in helper
assert "AIRTAG_SERVICE" in helper and "AIRTAG_CHARACTERISTIC" in helper
assert 'child.sendline("char-write-req " + handle + " AF")' in helper
assert "AirTag command submission uncertain" in helper
assert "device.Disconnect(" in helper
assert "ServicesResolved" in helper and "already connected" in helper
assert "WriteValue" in helper and '"type": dbus.String("request")' in helper
assert "Pair(" not in helper and "Trusted" not in helper and "Bonded" not in helper
assert "adapter_stable_id(adapter) != expected_id" in helper
assert "AIRTAG_BEEP_COMMAND" not in helper  # command is an exact local byte template, not arbitrary input
assert "bytes((0x01, 0x00, 0x03))" in helper
assert "bytes((0x00, 0x03))" in helper
assert "const bool direct_airtag = selected->direct_airtag" in select
assert "record.direct_airtag = platform::accumulate_airtag_evidence" in vm
assert "platform::is_airtag_advertisement(sighting.manufacturer_data)" in vm
update_sound = vm[vm.index("void BaseViewModel::update_bluetooth_sound()"):
                  vm.index("void BaseViewModel::update_bluetooth_capture()")]
assert update_sound.count("stop_bluetooth_sound") == 2
assert "stop_bluetooth_sound(true)" in update_sound
assert "invalidate_bluetooth_sound_target()" in update_sound
assert "apply_bluetooth_sound_accepted(message)" in update_sound
linux_target = cmake[cmake.index("add_executable(radio_power_transport_linux_test"):
                     cmake.index("add_test(NAME radio_power_transport_linux_test")]
assert "USE_DESKTOP=0" in linux_target
for source in ("tests/radio_power_transport_test.cpp", "src/platform/radio_power.cpp",
               "src/platform/ble_classify.cpp", "src/platform/wireless_adapters.cpp",
               "src/platform/wireless_capabilities.cpp"):
    assert source in linux_target
assert "${PROJECT_NAME}_platform" not in linux_target
assert "add_test(NAME radio_power_transport_linux_test COMMAND radio_power_transport_linux_test)" in cmake
assert 'char airtag[] = "airtag"' in radio and 'char bluez[] = "bluez"' in radio
assert "BluetoothFindMySoundSession bluetooth_sound_session_" in header
print("Find My Sound UI contracts passed")
