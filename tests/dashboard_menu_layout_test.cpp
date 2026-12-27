/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include "marauder_menu.h"

#include <cstddef>

using model::MarauderMenuAction;
using model::MarauderMenuModel;
namespace layout = model::marauder_menu_layout;

namespace {

bool select(MarauderMenuModel& menu, std::size_t index) {
    for (std::size_t guard = 0; guard <= menu.item_count(); ++guard) {
        if (menu.selected_index() == index) return true;
        menu.next();
    }
    return false;
}

bool slots_are_onscreen(std::size_t cursor, std::size_t count, std::size_t columns) {
    const auto first = layout::first_visible(cursor, count, columns);
    for (std::size_t slot = 0; slot < layout::visible_count(first, count); ++slot) {
        const auto y = layout::tile_y(slot, static_cast<int>(columns));
        const auto height = columns == 1 ? 24 : 47;
        if (y < 20 || y + height > 120) return false;
    }
    return true;
}

} // namespace

int main() {
    // Two-column five-item menus use two fixed pages and hide the unused slots.
    if (layout::page_count(5) != 2 || layout::page_number(0, 5) != 1 ||
        layout::page_number(4, 5) != 2) return 1;
    if (layout::first_visible(3, 5, 2) != 0 || layout::first_visible(4, 5, 2) != 4) return 2;
    if (layout::visible_count(4, 5) != 1 || layout::item_for_slot(4, 0, 5) != 4 ||
        layout::item_for_slot(4, 1, 5) != 5) return 3;

    // Seven-item paging has a three-item final page and never exposes a phantom fourth tile.
    if (layout::page_count(7) != 2 || layout::first_visible(6, 7, 2) != 4 ||
        layout::visible_count(4, 7) != 3 || layout::item_for_slot(4, 2, 7) != 6 ||
        layout::item_for_slot(4, 3, 7) != 7) return 4;
    for (std::size_t count : {std::size_t{5}, std::size_t{7}})
        for (std::size_t cursor = 0; cursor < count; ++cursor)
            if (!slots_are_onscreen(cursor, count, 2)) return 5;

    // List mode retains its four-row scrolling window rather than fixed page snapping.
    if (layout::first_visible(3, 7, 1) != 0 || layout::first_visible(4, 7, 1) != 1 ||
        layout::first_visible(6, 7, 1) != 3 || !slots_are_onscreen(6, 7, 1)) return 6;

    MarauderMenuModel menu;
    menu.activate();                  // WiFi
    menu.activate();                  // WiFi > Discover (five-item two-column grid)
    if (menu.columns() != 2 || menu.item_count() != 5) return 10;

    // Horizontal navigation crosses the 4/5 page edge in both directions.
    if (!select(menu, 3)) return 11;
    menu.move(1, 0);
    if (menu.selected_index() != 4 || layout::first_visible(menu.selected_index(), 5, 2) != 4) return 12;
    menu.move(-1, 0);
    if (menu.selected_index() != 3 || layout::first_visible(menu.selected_index(), 5, 2) != 0) return 13;

    // Vertical navigation reaches the incomplete page, wraps, and activation maps to the cursor.
    if (!select(menu, 2)) return 14;
    menu.move(0, 1);
    if (menu.selected_index() != 4 || menu.activate() != MarauderMenuAction::OpenPwnagotchi) return 15;
    menu.move(0, 1);
    if (menu.selected_index() != 0 || menu.activate() != MarauderMenuAction::OpenWifiScan) return 16;
    menu.move(0, -1);
    if (menu.selected_index() != 4) return 17;

    // Back restores the parent selection; returning re-enters at the submenu's first item.
    if (!menu.back() || menu.selected_index() != 0 || menu.item_count() != 4) return 18;
    menu.activate();
    if (menu.selected_index() != 0 || menu.item_count() != 5) return 19;

    // WiFi Attacks is the other two-column menu over capacity, including an unavailable tile.
    menu.back();
    if (!select(menu, 2)) return 20;
    menu.activate();
    if (menu.columns() != 2 || menu.item_count() != 6 || !menu.item(2).available || menu.item(3).available) return 21;
    if (!select(menu, 5) || menu.activate() != MarauderMenuAction::OpenEvilPortal) return 22;

    // Bluetooth Discover is intentionally a seven-item list; all rows remain reachable by wrap.
    menu.back();
    menu.back();
    if (!select(menu, 1)) return 23;
    menu.activate();
    menu.activate();
    if (menu.columns() != 1 || menu.item_count() != 7) return 24;
    menu.move(0, -1);
    if (menu.selected_index() != 6 ||
        menu.activate() != MarauderMenuAction::OpenBluetoothSerial) return 25;
    menu.move(0, 1);
    if (menu.selected_index() != 0 ||
        menu.activate() != MarauderMenuAction::OpenBluetoothDevices) return 26;

    return 0;
}
