/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace model {

enum class MarauderMenuId {
    Main,
    Wifi,
    WifiDiscover,
    WifiMonitor,
    WifiAttacks,
    WifiSetup,
    LanToolkit,
    Bluetooth,
    BluetoothDiscover,
    BluetoothMonitor,
    BluetoothAttacks,
    BluetoothAdvertisementAttacks,
    BluetoothSetup,
    Location,
    Device,
    Accounts,
    WardriveSettings,
    WardriveDwell,
    Display,
    FilesAndMemory,
};

enum class MarauderMenuAction {
    None,
    OpenWifiScan,
    OpenLanHosts,
    OpenLanServices,
    OpenLanActivity,
    OpenLanUdp,
    OpenStations,
    OpenProbeRequests,
    OpenDeauth,
    OpenChannelSwitch,
    OpenRidBroadcast,
    OpenKarma,
    OpenEvilPortal,
    OpenRawCapture,
    OpenChannelAnalyzer,
    OpenChannelSummary,
    OpenPwnagotchi,
    OpenBluetoothRaw,
    OpenBluetoothAnalyzer,
    OpenBluetoothDevices,
    OpenBluetoothAdapters,
    OpenBluetoothFindMy,
    OpenBluetoothIBeacon,
    OpenBluetoothFlipper,
    OpenBluetoothFlock,
    OpenBluetoothMeta,
    OpenBluetoothSerial,
    OpenBluetoothSwiftPair,
    OpenBluetoothAppleJuice,
    OpenBluetoothFindMySound,
    OpenRemoteId,
    OpenGpsInfo,
    OpenWardrive,
    OpenWardriveStats,
    OpenGeofences,
    OpenGpsTrack,
    OpenPineapple,
    OpenTraffic,
    OpenPcapFiles,
    OpenReconSessions,
    OpenLanSessions,
    OpenBluetoothEvidence,
    OpenWardriveFiles,
    OpenPortalFiles,
    OpenPortalCredentials,
    OpenMapPacks,
    CycleTrafficSource,
    ToggleExpansionUsb,
    ToggleGnssBackup,
    OpenAdapters,
    OpenDiagnostics,
    OpenUpdates,
    OpenC5Firmware,
    OpenActivity,
    CycleBatteryDisplay,
    CycleCensor,
    CycleWardriveDwell,
    ToggleWardriveSmartWeighting,
    CycleWardrivePriority,
    CycleWardriveAdapters,
    CycleWardriveMode,
    CycleWardriveLink,
    CycleClusterEncryption,
    ClusterKey,
    OpenRadioSetup,
    CycleStorage,
    CycleCache,
    Brightness,
    DimDelay,
    Reserve,
    UploadPolicy,
    WigleName,
    WigleToken,
    WdgKey,
    ImportCredentials,
    CheckWigle,
    CheckWdg,
};

enum class MarauderMenuColor {
    White,
    Cyan,
    Blue,
    Red,
    Green,
    LightGrey,
    Magenta,
    Purple,
    Orange,
    Yellow,
};

enum class RadioRequirement { None, Selected, Managed, Monitor, Bluetooth };

namespace marauder_menu_layout {

constexpr std::size_t visible_capacity = 4;
constexpr std::size_t page_count(std::size_t count) {
    return count ? (count + visible_capacity - 1) / visible_capacity : 0;
}
constexpr std::size_t page_number(std::size_t cursor, std::size_t count) {
    return count ? std::min(cursor, count - 1) / visible_capacity + 1 : 0;
}
constexpr std::size_t first_visible(std::size_t cursor, std::size_t count, std::size_t columns) {
    if (!count) return 0;
    cursor = std::min(cursor, count - 1);
    return columns == 1 ? (cursor >= visible_capacity ? cursor - (visible_capacity - 1) : 0) :
                          cursor / visible_capacity * visible_capacity;
}
constexpr std::size_t visible_count(std::size_t first, std::size_t count) {
    return first < count ? std::min(visible_capacity, count - first) : 0;
}
constexpr std::size_t item_for_slot(std::size_t first, std::size_t slot, std::size_t count) {
    return slot < visible_count(first, count) ? first + slot : count;
}
constexpr int tile_x(std::size_t slot, int columns, int width) {
    return 6 + static_cast<int>(slot % static_cast<std::size_t>(columns)) * (width + 4);
}
constexpr int tile_y(std::size_t slot, int columns) {
    return 20 + static_cast<int>(slot / static_cast<std::size_t>(columns)) * (columns == 1 ? 25 : 51);
}

} // namespace marauder_menu_layout

struct MarauderMenuItem {
    const char* label;
    MarauderMenuColor color{MarauderMenuColor::White};
    MarauderMenuAction action{MarauderMenuAction::None};
    MarauderMenuId submenu{MarauderMenuId::Main};
    bool opens_submenu{false};
    bool available{true};
    RadioRequirement radio{RadioRequirement::None};
};

class MarauderMenuModel {
public:
    MarauderMenuModel();

    const char* title() const;
    MarauderMenuId current_menu() const;
    std::size_t depth() const;
    bool can_go_back() const;
    std::size_t selected_index() const;
    std::size_t item_count() const;
    const MarauderMenuItem& item(std::size_t index) const;
    std::size_t columns() const;
    void move(int dx, int dy);
    void previous();
    void next();
    MarauderMenuAction activate();
    bool back();

private:
    struct Frame {
        MarauderMenuId menu;
        std::size_t selected;
    };

    std::vector<Frame> stack_;
};

} // namespace model
