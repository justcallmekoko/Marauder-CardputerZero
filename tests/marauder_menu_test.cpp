/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include "marauder_menu.h"

#include <string>
#include <vector>

using model::MarauderMenuAction;
using model::MarauderMenuModel;

namespace {

bool select_index(MarauderMenuModel& menu, std::size_t index) {
    while (menu.selected_index() != index) menu.next();
    return menu.selected_index() == index;
}

bool expect_actions(MarauderMenuModel& menu,
                    const std::vector<MarauderMenuAction>& actions,
                    int& failure,
                    int first_failure) {
    if (menu.item_count() != actions.size()) {
        failure = first_failure;
        return false;
    }
    for (std::size_t i = 0; i < actions.size(); ++i) {
        if (!select_index(menu, i) || menu.activate() != actions[i]) {
            failure = first_failure + static_cast<int>(i) + 1;
            return false;
        }
    }
    return true;
}

} // namespace

int main() {
    MarauderMenuModel menu;
    if (menu.item_count() != 5 || menu.columns() != 2 || menu.depth() != 1) return 1;
    const char* roots[] = {"WiFi", "Bluetooth", "LAN Toolkit", "Location", "Device"};
    for (std::size_t i = 0; i < 5; ++i) {
        if (std::string(menu.item(i).label) != roots[i] || !menu.item(i).opens_submenu) return 2 + static_cast<int>(i);
    }

    // Tile navigation wraps while preserving valid cells in uneven rows.
    menu.move(-1, 0);
    if (menu.selected_index() != 1) return 10;
    menu.move(0, -1);
    if (menu.selected_index() != 3) return 11;
    menu.move(1, 0);
    if (menu.selected_index() != 4) return 12;
    select_index(menu, 0);

    // WiFi is organized by intent. Attack placeholders remain visible.
    menu.activate();
    if (menu.depth() != 2 || menu.item_count() != 4 || std::string(menu.item(0).label) != "Discover" ||
        std::string(menu.item(1).label) != "Monitor" || std::string(menu.item(2).label) != "Attacks" ||
        std::string(menu.item(3).label) != "Setup") return 20;
    menu.activate();
    if (menu.depth() != 3 || menu.item_count() != 5 || std::string(menu.title()) != "WiFi > Discover") return 21;
    if (menu.activate() != MarauderMenuAction::OpenWifiScan) return 22;
    menu.next();
    if (menu.item(1).radio != model::RadioRequirement::Monitor) return 23;
    if (menu.activate() != MarauderMenuAction::OpenStations) return 23;
    menu.next();
    if (menu.item(2).radio != model::RadioRequirement::Monitor) return 24;
    if (menu.activate() != MarauderMenuAction::OpenProbeRequests) return 24;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenPineapple) return 25;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenPwnagotchi) return 25;
    menu.back();
    select_index(menu, 1);
    menu.activate();
    if (menu.item_count() != 4 || menu.activate() != MarauderMenuAction::OpenRawCapture) return 24;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenTraffic) return 25;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenChannelAnalyzer) return 25;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenChannelSummary) return 25;
    menu.back();
    select_index(menu, 2);
    menu.activate();
    if (menu.item_count() != 6 || !menu.item(0).available ||
        menu.activate() != MarauderMenuAction::OpenDeauth) return 26;
    menu.next();
    if (!menu.item(1).available || menu.activate() != MarauderMenuAction::OpenChannelSwitch ||
        !menu.item(2).available || menu.item(3).available || !menu.item(4).available ||
        !menu.item(5).available) return 26;
    if (menu.item(2).action != MarauderMenuAction::OpenRidBroadcast) return 26;
    select_index(menu, 4);
    if (menu.item(4).radio != model::RadioRequirement::Selected ||
        menu.activate() != MarauderMenuAction::OpenKarma) return 26;
    select_index(menu, 5);
    if (menu.item(5).radio != model::RadioRequirement::Selected ||
        menu.activate() != MarauderMenuAction::OpenEvilPortal) return 26;
    menu.back();
    select_index(menu, 3);
    menu.activate();
    if (menu.item_count() != 3 || menu.activate() != MarauderMenuAction::OpenAdapters) return 27;
    menu.next();
    if (menu.activate() != MarauderMenuAction::CycleTrafficSource) return 28;
    menu.next();
    if (menu.item(2).available || menu.activate() != MarauderMenuAction::None) return 29;
    menu.back();
    menu.back();

    // Wired/LAN discovery and service search are separate from radio collection.
    select_index(menu, 2);
    menu.activate();
    if (menu.columns() != 1 || menu.item_count() != 5 ||
        std::string(menu.title()) != "LAN Toolkit" ||
        menu.activate() != MarauderMenuAction::OpenLanHosts) return 30;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenLanServices) return 31;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenLanActivity) return 32;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenLanUdp) return 33;
    menu.next();
    if (menu.activate() != MarauderMenuAction::OpenLanSessions) return 34;
    menu.back();

    // Bluetooth filtered discovery is flattened into one keyboard-reachable list.
    select_index(menu, 1);
    menu.activate();
    if (menu.item_count() != 4 || std::string(menu.item(0).label) != "Discover" ||
        std::string(menu.item(1).label) != "Monitor" || std::string(menu.item(2).label) != "Attacks" ||
        std::string(menu.item(3).label) != "Setup") return 40;
    menu.activate();
    if (menu.columns() != 1 || menu.item_count() != 7 || std::string(menu.title()) != "Bluetooth > Discover") return 41;
    const MarauderMenuAction bluetooth_actions[] = {
        MarauderMenuAction::OpenBluetoothDevices,
        MarauderMenuAction::OpenBluetoothFindMy,
        MarauderMenuAction::OpenBluetoothIBeacon,
        MarauderMenuAction::OpenBluetoothFlipper,
        MarauderMenuAction::OpenBluetoothFlock,
        MarauderMenuAction::OpenBluetoothMeta,
        MarauderMenuAction::OpenBluetoothSerial,
    };
    for (std::size_t i = 0; i < 7; ++i) {
        if (menu.item(i).radio != model::RadioRequirement::Bluetooth) return 100 + static_cast<int>(i);
        if (!select_index(menu, i) || menu.activate() != bluetooth_actions[i]) return 42 + static_cast<int>(i);
    }
    menu.move(0, 1);
    if (menu.selected_index() != 0) return 50;
    menu.move(0, -1);
    if (menu.selected_index() != 6) return 51;
    menu.back();
    if (menu.selected_index() != 0) return 52;
    select_index(menu, 1);
    menu.activate();
    if (menu.item_count() != 2 || menu.item(0).radio != model::RadioRequirement::Bluetooth ||
        menu.activate() != MarauderMenuAction::OpenBluetoothRaw) return 53;
    menu.next();
    if (menu.item(1).radio != model::RadioRequirement::Bluetooth ||
        menu.activate() != MarauderMenuAction::OpenBluetoothAnalyzer) return 53;
    menu.back();
    select_index(menu, 2);
    menu.activate();
    if (menu.item_count() != 3 || !menu.item(0).available || !menu.item(0).opens_submenu ||
        !menu.item(1).available || menu.item(2).available) return 54;
    select_index(menu, 1);
    if (menu.item(1).radio != model::RadioRequirement::Bluetooth ||
        menu.activate() != MarauderMenuAction::OpenBluetoothFindMySound) return 54;
    select_index(menu, 0);
    menu.activate();
    if (menu.item_count() != 2 || std::string(menu.title()) != "Bluetooth > Attacks > Advertisements" ||
        menu.item(0).radio != model::RadioRequirement::Bluetooth ||
        menu.activate() != MarauderMenuAction::OpenBluetoothSwiftPair) return 54;
    menu.next();
    if (std::string(menu.item(1).label) != "Apple Juice" ||
        menu.item(1).radio != model::RadioRequirement::None ||
        menu.activate() != MarauderMenuAction::OpenBluetoothAppleJuice) return 54;
    menu.back();
    menu.back();
    select_index(menu, 3);
    menu.activate();
    if (menu.item_count() != 2 || menu.activate() != MarauderMenuAction::OpenBluetoothAdapters || menu.item(1).available) return 55;
    menu.back();
    menu.back();

    // Location keeps live GPS and collection workflows.
    select_index(menu, 3);
    menu.activate();
    if (menu.columns() != 1 || menu.item_count() != 5 || std::string(menu.title()) != "Location") return 60;
    const MarauderMenuAction location_actions[] = {
        MarauderMenuAction::OpenRemoteId,
        MarauderMenuAction::OpenWardrive,
        MarauderMenuAction::OpenWardriveStats,
        MarauderMenuAction::OpenGpsTrack,
        MarauderMenuAction::OpenGpsInfo,
    };
    for (std::size_t i = 0; i < 5; ++i) {
        if (!select_index(menu, i) || menu.activate() != location_actions[i]) return 61 + static_cast<int>(i);
    }
    menu.back();

    // Maps and wardrive configuration are direct Device entries.
    select_index(menu, 4);
    menu.activate();
    if (menu.columns() != 1 || menu.item_count() != 12) return 80;
    if (menu.activate() != MarauderMenuAction::OpenRadioSetup) return 81;
    select_index(menu, 1);
    if (std::string(menu.item(1).label) != "Expansion USB" ||
        menu.activate() != MarauderMenuAction::ToggleExpansionUsb) return 82;
    select_index(menu, 2);
    if (std::string(menu.item(2).label) != "GNSS Backup" ||
        menu.activate() != MarauderMenuAction::ToggleGnssBackup) return 82;
    select_index(menu, 3);
    if (std::string(menu.item(3).label) != "Offline Maps" ||
        menu.activate() != MarauderMenuAction::OpenMapPacks) return 82;
    select_index(menu, 4);
    if (std::string(menu.item(4).label) != "Wardrive Settings" ||
        menu.activate() != MarauderMenuAction::None || menu.depth() != 3 || menu.item_count() != 8) return 83;
    const MarauderMenuAction wardrive_actions[] = {
        MarauderMenuAction::None,
        MarauderMenuAction::CycleWardrivePriority,
        MarauderMenuAction::CycleWardriveAdapters,
        MarauderMenuAction::CycleWardriveMode,
        MarauderMenuAction::CycleWardriveLink,
        MarauderMenuAction::CycleClusterEncryption,
        MarauderMenuAction::ClusterKey,
        MarauderMenuAction::OpenGeofences,
    };
    for (std::size_t i = 0; i < 8; ++i) {
        if (!select_index(menu, i) || menu.activate() != wardrive_actions[i]) return 67 + static_cast<int>(i);
        if (i == 0) {
            if (menu.depth() != 4 || menu.item_count() != 2 || menu.columns() != 1 ||
                std::string(menu.title()) != "Channel Dwell" ||
                menu.activate() != MarauderMenuAction::CycleWardriveDwell) return 75;
            select_index(menu, 1);
            if (menu.activate() != MarauderMenuAction::ToggleWardriveSmartWeighting) return 76;
            menu.back();
        }
    }
    menu.back();
    if (menu.selected_index() != 4) return 70;

    // Device also contains presentation/privacy, files, accounts, activity, and diagnostics.
    select_index(menu, 5);
    menu.activate();
    int failure = 0;
    if (!expect_actions(menu, {MarauderMenuAction::Brightness, MarauderMenuAction::DimDelay,
                               MarauderMenuAction::CycleBatteryDisplay, MarauderMenuAction::CycleCensor},
                        failure, 82)) return failure;
    menu.back();
    select_index(menu, 6);
    menu.activate();
    if (!expect_actions(menu, {MarauderMenuAction::CycleStorage, MarauderMenuAction::OpenPcapFiles,
                               MarauderMenuAction::OpenReconSessions, MarauderMenuAction::OpenLanSessions,
                               MarauderMenuAction::OpenBluetoothEvidence, MarauderMenuAction::OpenWardriveFiles,
                               MarauderMenuAction::OpenPortalFiles, MarauderMenuAction::OpenPortalCredentials,
                               MarauderMenuAction::Reserve, MarauderMenuAction::CycleCache}, failure, 90)) return failure;
    menu.back();
    select_index(menu, 7);
    menu.activate();
    if (!expect_actions(menu, {MarauderMenuAction::UploadPolicy, MarauderMenuAction::WigleName,
                               MarauderMenuAction::WigleToken, MarauderMenuAction::WdgKey,
                               MarauderMenuAction::ImportCredentials,
                               MarauderMenuAction::CheckWigle, MarauderMenuAction::CheckWdg},
                        failure, 100)) return failure;
    menu.back();
    select_index(menu, 8);
    if (menu.activate() != MarauderMenuAction::OpenActivity) return 109;
    select_index(menu, 9);
    if (menu.activate() != MarauderMenuAction::OpenDiagnostics) return 110;
    select_index(menu, 10);
    if (menu.activate() != MarauderMenuAction::OpenUpdates) return 111;
    select_index(menu, 11);
    if (menu.activate() != MarauderMenuAction::OpenC5Firmware) return 112;

    // Back restores the selected row in every parent frame.
    if (!menu.back() || menu.selected_index() != 4 || menu.depth() != 1 || menu.back()) return 120;
    return 0;
}
