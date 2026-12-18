// SPDX-License-Identifier: AGPL-3.0-only
#include "gps_log.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("marauder-gps-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
#if defined(_WIN32)
    _putenv_s("HOME", root.string().c_str());
#else
    setenv("HOME", root.string().c_str(), 1);
#endif
    platform::gps::Log log;
    std::string error;
    assert(log.start(platform::gps::LogKind::Wardrive, 0, error));
    const auto wardrive = log.path();
    assert(log.access_point("AA:BB:CC:DD:EE:FF", "Test,\"AP\"", 6, 2437, -52, "WPA2", 407123456, -740123456));
    assert(log.access_point("AA:BB:CC:DD:EE:FF", "Test", 6, 2437, -60, "WPA2", 407123456, -740123456));
    assert(log.bluetooth_device("11:22:33:44:55:66", "Sensor", -68, "random", 407123456, -740123456));
    assert(log.bluetooth_device("11:22:33:44:55:66", "Sensor", -62, "random", 407123456, -740123456));
    assert(log.bluetooth_device("11:22:33:44:55:66", "Sensor", -61, "unknown", 407123456, -740123456));
    assert(log.access_point("AA:BB:CC:DD:EE:01", std::string("Bad\xFF\xC0") + "=Name", 11,
                            2462, -61, "WPA2", 407123456, -740123456));
    assert(log.bluetooth_device("11:22:33:44:55:01", "=FORMULA", -60, "random",
                                407123456, -740123456));
    assert(log.count() == 4 && log.bluetooth_count() == 2);
    log.stop();
    assert(log.count() == 4);
    log.reset();
    assert(log.count() == 0);
    std::ifstream file(wardrive);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    assert(text.find("utc,radio,address,name,channel,rssi_dbm,security,address_type,latitude,longitude,frequency_mhz") != std::string::npos);
    assert(text.find("WiFi,\"AA:BB:CC:DD:EE:FF\",\"Test,\"\"AP\"\"\",6,-52,\"WPA2\",,40.7123456,-74.0123456,2437") != std::string::npos);
    assert(text.find("Bluetooth,\"11:22:33:44:55:66\",\"Sensor\",,-68,,\"random\",40.7123456,-74.0123456,") != std::string::npos);
    assert(text.find("Bad\\xFF\\xC0=Name") != std::string::npos);
    assert(text.find("\"'=FORMULA\"") != std::string::npos);
    assert(text.find("frequency_mhz,name_escaped") != std::string::npos);
    assert(text.find("\"'=FORMULA\",,-60,,\"random\",40.7123456,-74.0123456,,1") != std::string::npos);
    assert(log.start(platform::gps::LogKind::Track, 0, error));
    assert(log.position(407123456, -740123456));
    assert(log.position(407123457, -740123456));
    assert(log.count() == 2);
    assert(log.path() != wardrive);
    log.stop();
    std::filesystem::remove_all(root);
}
