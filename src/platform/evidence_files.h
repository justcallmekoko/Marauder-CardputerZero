// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "lan_recon.h"
#include "radio_power.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace platform::evidence {
enum class Kind { Lan, Bluetooth };
struct File {
    std::string name;
    std::uintmax_t bytes{};
    std::int64_t modified{};
    std::uint64_t reports{};
    bool partial{};
};
struct LanSession {
    std::int64_t created{};
    lan::Interface interface;
    unsigned methods{};
    bool partial{};
    lan::Snapshot snapshot;
};

std::filesystem::path directory(Kind kind);
std::vector<File> list(Kind kind);
bool save_lan(const LanSession& session, std::string& name, std::string& error);
bool load_lan(const std::string& name, LanSession& session, std::string& error);
bool export_to_usb(Kind kind, const std::string& name, const std::filesystem::path& mount,
                   std::string& error);

class BleWriter {
public:
    bool start(const std::string& adapter, std::string& error);
    bool append(const BluetoothObservation& report, std::string& error);
    void stop();
    bool active() const { return output_.is_open(); }
    const std::string& name() const { return name_; }
    std::uint64_t count() const { return count_; }
private:
    std::ofstream output_;
    std::string name_, adapter_;
    std::uint64_t count_{};
};
} // namespace platform::evidence
