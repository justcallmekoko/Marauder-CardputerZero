#!/usr/bin/env python3
from pathlib import Path

root = Path(__file__).resolve().parents[1]
screen = (root / "src/view/screens/dashboard_screen.cpp").read_text()
model = (root / "src/model/marauder_menu.cpp").read_text()
header = (root / "src/model/marauder_menu.h").read_text()

render = screen[screen.index("void DashboardScreen::render_menu()"):
                screen.index("void DashboardScreen::menu_changed_cb")]
assert "first_visible(" in render and "cursor, item_count" in render
assert "item_for_slot(first, slot, item_count)" in render
assert "tile_x(slot, columns, width)" in render
assert "tile_y(slot, columns)" in render
assert "i / columns" not in render and "i % columns" not in render
assert "if (i >= item_count)" in render and "LV_OBJ_FLAG_HIDDEN" in render
assert "page_number(cursor, item_count)" in render and "page_count(item_count)" in render
assert "if (list) set_key_guide" in render
assert "editing_credential()" in render and "credential_prompt()" in render
assert "settings_message()" in render

assert "visible_capacity = 4" in header
assert "columns == 1 ? (cursor >= visible_capacity" in header
assert "page_last + 1 < count" in model
assert "page_first - 1" in model
print("dashboard fixed-viewport render contracts passed")
