#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
vm = (ROOT / 'src/viewmodel/base_viewmodel.cpp').read_text()
app = (ROOT / 'src/app/app.cpp').read_text()
screen = (ROOT / 'src/view/screens/bluetooth_capture_screen.cpp').read_text()

show = vm[vm.index('void BaseViewModel::show_bluetooth_page('):
          vm.index('void BaseViewModel::show_find_my_sound_page()')]
select = vm[vm.index('void BaseViewModel::bluetooth_select()'):
            vm.index('void BaseViewModel::bluetooth_back()')]
update = vm[vm.index('void BaseViewModel::update_bluetooth_capture()'):
            vm.index('void BaseViewModel::update_remote_bluetooth()')]

# A dedicated filtered scan must open the selectable device list even when no
# matching record is cached yet. It still starts discovery until a match exists.
assert 'bluetooth_view_ = (device_list || filter != 0) ? 2 : 0;' in show
assert 'const bool collected = filter != 0 ?' in show
assert 'device_list && !bluetooth_devices_.empty()' in show
assert 'if (!collected) bluetooth_start_stop();' in show
assert 'bluetooth_builder_ = filter != 0 || device_list;' in show

# Find My uses that filtered entry path; raw advertisements remain feed view 0.
assert 'show_bluetooth_page(platform::ble::bit(platform::ble::Kind::FindMy));' in vm
assert 'case Action::OpenBluetoothRaw: show_bluetooth_page(0);' in vm

# The first live report updates the selectable inventory and Enter opens actions
# without requiring the screen to be exited and re-entered.
assert 'bluetooth_devices_.push_back' in update
assert 'if (changed) bluetooth_generation_.set' in update
assert 'bluetooth_view_ == 2 && bluetooth_selected()' in select
assert 'bluetooth_view_ = 3;' in select
assert 'devices ? "F/X Browse  Enter Actions  D Scan  I Keys"' in screen
assert 'view_model_.bluetooth_select();' in app

print('Filtered Bluetooth scans expose live selectable results')
