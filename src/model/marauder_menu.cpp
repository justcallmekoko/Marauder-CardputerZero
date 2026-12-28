/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include "marauder_menu.h"

#include <algorithm>
#include <stdexcept>

namespace model {
namespace {

using Action = MarauderMenuAction;
using Color = MarauderMenuColor;
using Id = MarauderMenuId;
using Item = MarauderMenuItem;

const std::vector<Item>& items_for(Id menu) {
    static const std::vector<Item> main = {
        {"WiFi", Color::Green, Action::None, Id::Wifi, true, true},
        {"Bluetooth", Color::Cyan, Action::None, Id::Bluetooth, true, true},
        {"LAN Toolkit", Color::Blue, Action::None, Id::LanToolkit, true, true},
        {"Location", Color::Red, Action::None, Id::Location, true, true},
        {"Device", Color::Purple, Action::None, Id::Device, true, true},
    };
    static const std::vector<Item> wifi = {
        {"Discover", Color::Orange, Action::None, Id::WifiDiscover, true, true},
        {"Monitor", Color::Yellow, Action::None, Id::WifiMonitor, true, true},
        {"Attacks", Color::Red, Action::None, Id::WifiAttacks, true, true},
        {"Setup", Color::Purple, Action::None, Id::WifiSetup, true, true},
    };
    static const std::vector<Item> wifi_discover = {
        {"Access Points", Color::Orange, Action::OpenWifiScan, Id::Main, false, true, RadioRequirement::Monitor},
        {"Stations", Color::Cyan, Action::OpenStations, Id::Main, false, true, RadioRequirement::Monitor},
        {"Probe Requests", Color::Magenta, Action::OpenProbeRequests, Id::Main, false, true, RadioRequirement::Monitor},
        {"Pineapple Detector", Color::Yellow, Action::OpenPineapple, Id::Main, false, true, RadioRequirement::Monitor},
        {"Pwnagotchi", Color::Magenta, Action::OpenPwnagotchi, Id::Main, false, true, RadioRequirement::Monitor},
    };
    static const std::vector<Item> lan_toolkit = {
        {"Host Discovery", Color::Green, Action::OpenLanHosts, Id::Main, false, true},
        {"Service Search", Color::Blue, Action::OpenLanServices, Id::Main, false, true},
        {"Live LAN", Color::Cyan, Action::OpenLanActivity, Id::Main, false, true},
        {"UDP Services", Color::Purple, Action::OpenLanUdp, Id::Main, false, true},
        {"Saved sessions", Color::Cyan, Action::OpenLanSessions, Id::Main, false, true},
    };
    static const std::vector<Item> wifi_monitor = {
        {"Raw Frames", Color::Orange, Action::OpenRawCapture, Id::Main, false, true, RadioRequirement::Monitor},
        {"Traffic Graph", Color::Green, Action::OpenTraffic, Id::Main, false, true, RadioRequirement::Selected},
        {"Channel Analyzer", Color::Cyan, Action::OpenChannelAnalyzer, Id::Main, false, true, RadioRequirement::Monitor},
        {"Channel Summary", Color::Blue, Action::OpenChannelSummary, Id::Main, false, true, RadioRequirement::Monitor},
    };
    static const std::vector<Item> wifi_attacks = {
        {"Deauth", Color::Red, Action::OpenDeauth, Id::Main, false, true, RadioRequirement::Monitor},
        {"Channel Switch", Color::Orange, Action::OpenChannelSwitch, Id::Main, false, true, RadioRequirement::Monitor},
        {"RID Broadcast", Color::Orange, Action::OpenRidBroadcast, Id::Main, false, true, RadioRequirement::Monitor},
        {"Beacon Spam", Color::Orange, Action::None, Id::Main, false, false},
        {"Karma", Color::Magenta, Action::OpenKarma, Id::Main, false, true, RadioRequirement::Selected},
        {"Evil Portal", Color::Magenta, Action::OpenEvilPortal, Id::Main, false, true, RadioRequirement::Selected},
    };
    static const std::vector<Item> wifi_setup = {
        {"WiFi Adapter", Color::Purple, Action::OpenAdapters, Id::Main, false, true},
        {"Traffic Source", Color::Yellow, Action::CycleTrafficSource, Id::Main, false, true},
        {"Saved Networks", Color::LightGrey, Action::None, Id::Main, false, false},
    };
    static const std::vector<Item> bluetooth = {
        {"Discover", Color::Orange, Action::None, Id::BluetoothDiscover, true, true},
        {"Monitor", Color::Yellow, Action::None, Id::BluetoothMonitor, true, true},
        {"Attacks", Color::Red, Action::None, Id::BluetoothAttacks, true, true},
        {"Setup", Color::Purple, Action::None, Id::BluetoothSetup, true, true},
    };
    static const std::vector<Item> bluetooth_discover = {
        {"Nearby Devices", Color::Cyan, Action::OpenBluetoothDevices, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Find My", Color::Green, Action::OpenBluetoothFindMy, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"iBeacon", Color::Blue, Action::OpenBluetoothIBeacon, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Flipper", Color::Magenta, Action::OpenBluetoothFlipper, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Flock", Color::Orange, Action::OpenBluetoothFlock, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Meta", Color::Purple, Action::OpenBluetoothMeta, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Serial Modules", Color::Red, Action::OpenBluetoothSerial, Id::Main, false, true, RadioRequirement::Bluetooth},
    };
    static const std::vector<Item> bluetooth_monitor = {
        {"Raw Advertisements", Color::Cyan, Action::OpenBluetoothRaw, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Activity Analyzer", Color::Blue, Action::OpenBluetoothAnalyzer, Id::Main, false, true, RadioRequirement::Bluetooth},
    };
    static const std::vector<Item> bluetooth_attacks = {
        {"Advertisement tools", Color::Orange, Action::None, Id::BluetoothAdvertisementAttacks, true, true},
        {"Find My Sound", Color::Cyan, Action::OpenBluetoothFindMySound, Id::Main, false, true, RadioRequirement::Bluetooth},
        {"Spoofing tools", Color::Red, Action::None, Id::Main, false, false},
    };
    static const std::vector<Item> bluetooth_advertisement_attacks = {
        {"Swift Pair", Color::Orange, Action::OpenBluetoothSwiftPair, Id::Main, false, true, RadioRequirement::Bluetooth},
        // Raw HCI requires the explicitly selected dedicated controller to be Off,
        // so the page performs its own stricter gate instead of the normal On-only
        // Bluetooth collection preflight. Opening the review page never transmits.
        {"Apple Juice", Color::Red, Action::OpenBluetoothAppleJuice, Id::Main, false, true, RadioRequirement::None},
    };
    static const std::vector<Item> bluetooth_setup = {
        {"Bluetooth Adapter", Color::Purple, Action::OpenBluetoothAdapters, Id::Main, false, true},
        {"Saved Devices", Color::LightGrey, Action::None, Id::Main, false, false},
    };
    static const std::vector<Item> location = {
        {"Remote ID", Color::Magenta, Action::OpenRemoteId, Id::Main, false, true},
        {"Wardrive", Color::Green, Action::OpenWardrive, Id::Main, false, true},
        {"Wardrive Stats", Color::Cyan, Action::OpenWardriveStats, Id::Main, false, true},
        {"GPS Track", Color::Orange, Action::OpenGpsTrack, Id::Main, false, true},
        {"GPS Status", Color::Red, Action::OpenGpsInfo, Id::Main, false, true},
    };
    static const std::vector<Item> device = {
        {"Radio Setup", Color::Cyan, Action::OpenRadioSetup, Id::Main, false, true},
        {"Expansion USB", Color::Cyan, Action::ToggleExpansionUsb, Id::Main, false, true},
        {"GNSS Backup", Color::Green, Action::ToggleGnssBackup, Id::Main, false, true},
        {"Offline Maps", Color::Cyan, Action::OpenMapPacks, Id::Main, false, true},
        {"Wardrive Settings", Color::Yellow, Action::None, Id::WardriveSettings, true, true},
        {"Display & Privacy", Color::Green, Action::None, Id::Display, true, true},
        {"Files & Storage", Color::Blue, Action::None, Id::FilesAndMemory, true, true},
        {"Accounts & Uploads", Color::Magenta, Action::None, Id::Accounts, true, true},
        {"Activity", Color::Orange, Action::OpenActivity, Id::Main, false, true},
        {"System Info", Color::Purple, Action::OpenDiagnostics, Id::Main, false, true},
        {"App Updates", Color::Cyan, Action::OpenUpdates, Id::Main, false, true},
        {"C5 Wardriver Flash", Color::Orange, Action::OpenC5Firmware, Id::Main, false, true},
    };
    static const std::vector<Item> wardrive_settings = {
        {"Channel dwell", Color::Green, Action::None, Id::WardriveDwell, true, true},
        {"Priority channels", Color::Yellow, Action::CycleWardrivePriority, Id::Main, false, true},
        {"WiFi adapters", Color::Cyan, Action::CycleWardriveAdapters, Id::Main, false, true},
        {"Cluster mode", Color::Purple, Action::CycleWardriveMode, Id::Main, false, true},
        {"Core link radio", Color::Blue, Action::CycleWardriveLink, Id::Main, false, true},
        {"C5 encryption", Color::Purple, Action::CycleClusterEncryption, Id::Main, false, true},
        {"C5 shared key", Color::Purple, Action::ClusterKey, Id::Main, false, true},
        {"Geofences", Color::Magenta, Action::OpenGeofences, Id::Main, false, true},
    };
    static const std::vector<Item> wardrive_dwell = {
        {"Dwell time", Color::Green, Action::CycleWardriveDwell, Id::Main, false, true},
        {"Smart weighting", Color::Cyan, Action::ToggleWardriveSmartWeighting, Id::Main, false, true},
    };
    static const std::vector<Item> display = {
        {"Brightness", Color::Green, Action::Brightness, Id::Main, false, true},
        {"Dim after", Color::Green, Action::DimDelay, Id::Main, false, true},
        {"Battery display", Color::Green, Action::CycleBatteryDisplay, Id::Main, false, true},
        {"Censor display", Color::Magenta, Action::CycleCensor, Id::Main, false, true},
    };
    static const std::vector<Item> accounts = {
        {"Upload policy", Color::Purple, Action::UploadPolicy, Id::Main, false, true},
        {"WiGLE API name", Color::Cyan, Action::WigleName, Id::Main, false, true},
        {"WiGLE API token", Color::Cyan, Action::WigleToken, Id::Main, false, true},
        {"WDGWars API key", Color::Magenta, Action::WdgKey, Id::Main, false, true},
        {"Import credentials", Color::Green, Action::ImportCredentials, Id::Main, false, true},
        {"Check WiGLE login", Color::Cyan, Action::CheckWigle, Id::Main, false, true},
        {"Check WDGWars key", Color::Magenta, Action::CheckWdg, Id::Main, false, true},
    };

    static const std::vector<Item> files_memory = {
        {"Screenshots", Color::Blue, Action::CycleStorage, Id::Main, false, true},
        {"Saved captures", Color::Red, Action::OpenPcapFiles, Id::Main, false, true},
        {"Recon sessions", Color::Cyan, Action::OpenReconSessions, Id::Main, false, true},
        {"LAN sessions", Color::Blue, Action::OpenLanSessions, Id::Main, false, true},
        {"Bluetooth evidence", Color::Cyan, Action::OpenBluetoothEvidence, Id::Main, false, true},
        {"Wardrive logs", Color::Green, Action::OpenWardriveFiles, Id::Main, false, true},
        {"Portal HTML", Color::Magenta, Action::OpenPortalFiles, Id::Main, false, true},
        {"Portal credentials", Color::Orange, Action::OpenPortalCredentials, Id::Main, false, true},
        {"Keep free", Color::Blue, Action::Reserve, Id::Main, false, true},
        {"Image cache", Color::Purple, Action::CycleCache, Id::Main, false, true},
    };
    switch (menu) {
        case Id::FilesAndMemory: return files_memory;
        case Id::Main: return main;
        case Id::Wifi: return wifi;
        case Id::WifiDiscover: return wifi_discover;
        case Id::WifiMonitor: return wifi_monitor;
        case Id::WifiAttacks: return wifi_attacks;
        case Id::WifiSetup: return wifi_setup;
        case Id::LanToolkit: return lan_toolkit;
        case Id::Bluetooth: return bluetooth;
        case Id::BluetoothDiscover: return bluetooth_discover;
        case Id::BluetoothMonitor: return bluetooth_monitor;
        case Id::BluetoothAttacks: return bluetooth_attacks;
        case Id::BluetoothAdvertisementAttacks: return bluetooth_advertisement_attacks;
        case Id::BluetoothSetup: return bluetooth_setup;
        case Id::Location: return location;
        case Id::Device: return device;
        case Id::WardriveSettings: return wardrive_settings;
        case Id::WardriveDwell: return wardrive_dwell;
        case Id::Display: return display;
        case Id::Accounts: return accounts;
    }
    return main;
}

const char* title_for(Id menu) {
    switch (menu) {
        case Id::Main: return "MARAUDER";
        case Id::Wifi: return "WiFi";
        case Id::WifiDiscover: return "WiFi > Discover";
        case Id::WifiMonitor: return "WiFi > Monitor";
        case Id::WifiAttacks: return "WiFi > Attacks";
        case Id::WifiSetup: return "WiFi > Setup";
        case Id::LanToolkit: return "LAN Toolkit";
        case Id::Bluetooth: return "Bluetooth";
        case Id::BluetoothDiscover: return "Bluetooth > Discover";
        case Id::BluetoothMonitor: return "Bluetooth > Monitor";
        case Id::BluetoothAttacks: return "Bluetooth > Attacks";
        case Id::BluetoothAdvertisementAttacks: return "Bluetooth > Attacks > Advertisements";
        case Id::BluetoothSetup: return "Bluetooth > Setup";
        case Id::Location: return "Location";
        case Id::Device: return "Device";
        case Id::WardriveSettings: return "Wardrive Settings";
        case Id::WardriveDwell: return "Channel Dwell";
        case Id::Display: return "Display & Privacy";
        case Id::Accounts: return "Accounts & Uploads";
        case Id::FilesAndMemory: return "Files & Storage";
    }
    return "MARAUDER";
}

} // namespace

MarauderMenuModel::MarauderMenuModel() : stack_{{MarauderMenuId::Main, 0}} {}
const char* MarauderMenuModel::title() const { return title_for(current_menu()); }
MarauderMenuId MarauderMenuModel::current_menu() const { return stack_.back().menu; }
std::size_t MarauderMenuModel::depth() const { return stack_.size(); }
bool MarauderMenuModel::can_go_back() const { return stack_.size() > 1; }
std::size_t MarauderMenuModel::selected_index() const { return stack_.back().selected; }
std::size_t MarauderMenuModel::item_count() const { return items_for(current_menu()).size(); }
const MarauderMenuItem& MarauderMenuModel::item(std::size_t index) const {
    const auto& items = items_for(current_menu());
    if (index >= items.size()) throw std::out_of_range("Marauder menu item");
    return items[index];
}
std::size_t MarauderMenuModel::columns() const {
    switch (current_menu()) {
        case MarauderMenuId::WardriveSettings:
        case MarauderMenuId::WardriveDwell:
        case MarauderMenuId::Display:
        case MarauderMenuId::Device:
        case MarauderMenuId::FilesAndMemory:
        case MarauderMenuId::Accounts:
        case MarauderMenuId::BluetoothDiscover:
        case MarauderMenuId::LanToolkit:
        case MarauderMenuId::Location: return 1;
        default: return 2;
    }
}

void MarauderMenuModel::move(int dx, int dy) {
    const int width = static_cast<int>(columns());
    const int count = static_cast<int>(item_count());
    if (!count) return;
    const int current = static_cast<int>(selected_index());
    const auto wrap = [](int value, int size) { return (value % size + size) % size; };
    if (width == 1) {
        if (dy) stack_.back().selected = wrap(current + dy, count);
        return;
    }
    if (dx) {
        const int page_first = current / static_cast<int>(marauder_menu_layout::visible_capacity) *
                               static_cast<int>(marauder_menu_layout::visible_capacity);
        const int page_last = std::min(count, page_first +
            static_cast<int>(marauder_menu_layout::visible_capacity)) - 1;
        if (dx > 0 && current == page_last && page_last + 1 < count)
            stack_.back().selected = page_last + 1;
        else if (dx < 0 && current == page_first && page_first > 0)
            stack_.back().selected = page_first - 1;
        else {
            const int first = current / width * width;
            const int cells = std::min(width, count - first);
            stack_.back().selected = first + wrap(current - first + dx, cells);
        }
    } else if (dy) {
        const int rows = (count + width - 1) / width;
        const int column = current % width;
        for (int step = 1; step <= rows; ++step) {
            const int candidate = wrap(current / width + dy * step, rows) * width + column;
            if (candidate < count) {
                stack_.back().selected = candidate;
                break;
            }
        }
    }
}

void MarauderMenuModel::previous() {
    auto& frame = stack_.back();
    const auto count = item_count();
    frame.selected = frame.selected == 0 ? count - 1 : frame.selected - 1;
}
void MarauderMenuModel::next() {
    auto& frame = stack_.back();
    frame.selected = (frame.selected + 1) % item_count();
}
MarauderMenuAction MarauderMenuModel::activate() {
    const auto selected = item(selected_index());
    if (!selected.available) return MarauderMenuAction::None;
    if (selected.opens_submenu) {
        stack_.push_back({selected.submenu, 0});
        return MarauderMenuAction::None;
    }
    return selected.action;
}
bool MarauderMenuModel::back() {
    if (stack_.size() <= 1) return false;
    stack_.pop_back();
    return true;
}

} // namespace model
