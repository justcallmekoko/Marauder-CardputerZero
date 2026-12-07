// SPDX-License-Identifier: AGPL-3.0-only
#include "wireless_adapters.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

void put(const fs::path& path, const std::string& value) {
    std::ofstream out(path);
    assert(out);
    out << value << '\n';
}

int main() {
    const auto base = fs::temp_directory_path() / ("marauder-adapter-test-" + std::to_string(getpid()));
    const auto root = base / "net";
    const auto link = root / "wlan1";
    const auto absent = platform::wireless::enumerate_identity(root.string());
    assert(!absent.error.empty() && absent.adapters.empty());
    fs::create_directories(link / "wireless");
    fs::create_directories(base / "devices/radio");
    fs::create_directories(base / "phys/phy0");
    fs::create_directory_symlink(base / "devices/radio", link / "device");
    fs::create_directory_symlink(base / "phys/phy0", link / "phy80211");
    put(link / "ifindex", "4");
    put(link / "type", "803");
    put(link / "operstate", "up");
    put(link / "address", "02:00:00:00:00:01");
    put(link / "addr_assign_type", "0");

    auto first = platform::wireless::enumerate_identity(root.string());
    assert(first.error.empty() && first.adapters.size() == 1);
    assert(first.adapters[0].stable_id == "mac:02:00:00:00:00:01");
    assert(first.adapters[0].ifindex == "4" && first.adapters[0].monitor_status == "On");
    assert(first.adapters[0].phy_path == fs::canonical(base / "phys/phy0"));

    put(link / "ifindex", "5");
    auto recreated = platform::wireless::enumerate_identity(root.string());
    assert(recreated.adapters.size() == 1);
    assert(recreated.adapters[0].stable_id == first.adapters[0].stable_id);
    assert(recreated.adapters[0].ifindex == "5");
    assert(recreated.adapters[0].frequencies.empty());

    const auto iw = base / "fake-iw";
    { std::ofstream out(iw); out << "#!/bin/sh\ncat <<'EOF'\nWiphy phy0\n"
        "Supported interface modes:\n * managed\n * monitor\nBand 1:\n"
        " * 2412 MHz [1]\n * 2437 MHz [6]\nEOF\n"; }
    assert(chmod(iw.c_str(), 0700) == 0);
    assert(platform::wireless::populate_monitor_capabilities_with_binary(recreated.adapters[0], iw.string()));
    assert(recreated.adapters[0].monitor_mode == platform::wireless::CapabilityState::Supported);
    assert(recreated.adapters[0].bands == "2.4 GHz");
    assert((recreated.adapters[0].frequencies == std::vector<unsigned>{2412, 2437}));

    auto unusable = recreated.adapters[0];
    { std::ofstream out(iw); out << "#!/bin/sh\nprintf 'Wiphy phy0\nSupported interface modes:\n * managed\n'\n"; }
    assert(!platform::wireless::populate_monitor_capabilities_with_binary(unusable, iw.string()));
    assert(unusable.monitor_mode == platform::wireless::CapabilityState::Unsupported);
    assert(unusable.frequencies.empty());
    assert(unusable.capability_note == "Kernel lacks monitor mode");

    put(link / "address", "02:00:00:00:00:02");
    auto replacement = platform::wireless::enumerate_identity(root.string());
    assert(replacement.adapters.size() == 1);
    assert(replacement.adapters[0].stable_id != first.adapters[0].stable_id);
    fs::remove_all(base);
}
