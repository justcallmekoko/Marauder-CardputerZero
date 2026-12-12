#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Regression contracts for Bluetooth adapter selection during inventory refresh."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
vm = (root / "src/viewmodel/base_viewmodel.cpp").read_text()
screen = (root / "src/view/screens/adapters_screen.cpp").read_text()
app = (root / "src/app/app.cpp").read_text()

select = vm[vm.index("void BaseViewModel::select_bluetooth_adapter()"):
            vm.index("void BaseViewModel::bluetooth_start_stop()")]
refresh = vm[vm.index("void BaseViewModel::finish_radio_setting()"):
             vm.index("bool BaseViewModel::marauder_menu_back()")]
render = screen[screen.index("void AdaptersScreen::render_bluetooth()"):
                screen.index("} // namespace screen")]

# A powered-off controller remains selectable; collection preflight handles
# enabling it, while the raw-HCI function can intentionally use it powered off.
assert "model_.set_selected_bluetooth_id(radio.id)" in select
assert 'radio.state != "On"' not in select
assert 'radio.state == "On" && !vm.radio_busy()' not in render
assert "Enter to use for collection" not in render

# An asynchronous inventory refresh must preserve the user's highlighted ID,
# even when a different adapter is currently saved or inventory order changes.
assert "const auto bluetooth_indices = bluetooth_adapter_indices();" in refresh
assert "const std::string highlighted_bluetooth_id" in refresh
assert "radios()[indices[i]].id == highlighted_bluetooth_id" in refresh

# Scan preflight must lead directly to the power control for a selected off
# adapter, while a missing selection still opens the adapter picker.
assert "DialogAction::OpenRadioSetup" in app
assert 'warning == "Enable selected Bluetooth adapter"' in app
assert "show_radio_setup_page(true)" in app

print("Bluetooth adapter selection and refresh contracts pass")
