// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "c5_protocol/DeliveryProtocol.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace platform::cluster {

using Mac = std::array<uint8_t, 6>;
using Lmk = std::array<uint8_t, 16>;
inline constexpr Mac Broadcast{{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};
inline constexpr unsigned ControlChannel = 6;
inline constexpr unsigned ControlFrequencyMHz = 2437;
inline constexpr std::size_t MaxNodes = 24;

enum class Kind { Wifi, Wifi6, Ble };
enum class LegacyType : uint8_t {
    CoreRequest = 1, CoreReply = 2, Heartbeat = 3,
    Text = 4, Admin = 5, RecordAck = 6
};

struct AirFrame {
    Mac source{}, destination{};
    std::vector<uint8_t> payload;
    int rssi{-128};
    bool has_rssi{};
    bool protected_frame{};
    uint64_t packet_number{};
};

struct LegacyMessage {
    LegacyType type{};
    uint32_t counter{};
    std::string text;
};

struct Observation {
    Mac source{}, address{};
    std::string name, security;
    int channel{}, rssi{};
    Kind kind{Kind::Wifi};
    bool reliable{};
    Delivery::RecordId record_id{};
    uint32_t legacy_counter{};
};

bool parse_mac(const std::string& text, Mac& mac);
std::string mac_string(const Mac& mac);
bool parse_air_frame(const uint8_t* bytes, std::size_t length, AirFrame& frame,
                     const Lmk* lmk = nullptr);
std::vector<uint8_t> make_air_frame(const Mac& source, const Mac& destination,
                                    const uint8_t* payload, std::size_t length,
                                    uint16_t sequence, uint32_t random_value);
bool parse_legacy(const uint8_t* bytes, std::size_t length, LegacyMessage& message);
std::array<uint8_t, 212> make_legacy(LegacyType type, uint32_t counter,
                                     const std::string& text = {});
bool parse_observation(const uint8_t* bytes, std::size_t length, Observation& observation);
int frequency_mhz(Kind kind, int channel);
const std::array<uint8_t, 40>& scan_channels();

} // namespace platform::cluster
