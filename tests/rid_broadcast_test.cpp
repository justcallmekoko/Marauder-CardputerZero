// SPDX-License-Identifier: AGPL-3.0-only
// Unit tests for the shared Remote ID broadcast helpers: fleet slots, random
// identity, orbit telemetry, Mercator math, and ASTM Wi-Fi RID beacon layout.
#include "rid_broadcast.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

using namespace platform::ridtx;

namespace {

uint32_t rng_next() {
    static uint32_t state = 1;
    return state = state * 1664525u + 1013904223u;
}

uint32_t rng_zero() { return 0; }

bool is_alnum_upper(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

FakeDrone make_drone(const int32_t lat_e7, const int32_t lon_e7) {
    std::array<FakeDrone, 1> fleet{};
    std::size_t count = 0;
    std::size_t index = 0;
    const bool ok = add_drone(fleet.data(), &count, fleet.size(), lat_e7, lon_e7,
                              1000u, rng_next, &index);
    assert(ok && index == 0);
    return fleet[0];
}

int find_subsequence(const uint8_t* data, size_t length, const uint8_t* pattern, size_t pattern_length) {
    if (pattern_length > length) return -1;
    for (size_t i = 0; i + pattern_length <= length; ++i)
        if (std::memcmp(data + i, pattern, pattern_length) == 0) return static_cast<int>(i);
    return -1;
}

int32_t read_i32_le(const uint8_t* p) {
    return static_cast<int32_t>(static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
        static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

int main() {
    // --- Fleet slots -------------------------------------------------------
    std::array<FakeDrone, kMaxDrones> fleet{};
    std::size_t count = 0;
    for (unsigned i = 0; i < kMaxDrones; ++i) {
        std::size_t index = 0;
        assert(add_drone(fleet.data(), &count, fleet.size(), 400000000 + i, -50000000,
                         1000u, rng_next, &index));
        assert(index == i && fleet[i].in_use);
    }
    assert(count == kMaxDrones);
    std::size_t overflow = 0;
    assert(!add_drone(fleet.data(), &count, fleet.size(), 400000000, -50000000,
                      1000u, rng_next, &overflow));
    assert(count == kMaxDrones);
    assert(remove_drone_at(fleet.data(), &count, fleet.size(), 3));
    assert(count == kMaxDrones - 1 && !fleet[3].in_use);
    std::size_t refill = 0;
    assert(add_drone(fleet.data(), &count, fleet.size(), 400000009, -50000000,
                     1000u, rng_next, &refill));
    clear_fleet(fleet.data(), &count, fleet.size());
    assert(count == 0);
    for (const auto& drone : fleet) assert(!drone.in_use);

    // --- Random identity ---------------------------------------------------
    const FakeDrone probe = make_drone(400000000, -50000000);
    assert(probe.uas_id[0] == 'R' && probe.uas_id[1] == 'X' && probe.uas_id[2] == '-');
    for (int i = 3; i < 11; ++i) assert(is_alnum_upper(probe.uas_id[i]));
    assert(probe.uas_id[11] == '\0');
    assert((probe.mac[0] & 0x02) != 0);  // locally administered
    assert(probe.in_use && probe.started_ms == 1000u);
    assert(probe.orbit_radius_m > 0.0f && probe.orbit_period_s > 0.0f);

    // --- Orbit telemetry ---------------------------------------------------
    const auto start = compute_telemetry(probe, probe.started_ms);
    const auto half = compute_telemetry(probe, probe.started_ms +
        static_cast<uint32_t>(probe.orbit_period_s * 1000.0f) / 2U);
    const auto full = compute_telemetry(probe, probe.started_ms +
        static_cast<uint32_t>(probe.orbit_period_s * 1000.0f));
    assert(start.latitude_e7 != half.latitude_e7 || start.longitude_e7 != half.longitude_e7);
    assert(std::abs(start.latitude_e7 - full.latitude_e7) < 50);  // full revolution closes
    assert(std::abs(start.longitude_e7 - full.longitude_e7) < 50);
    const double circumference = 2.0 * 3.14159265358979 * probe.orbit_radius_m;
    const double expected_speed = circumference / probe.orbit_period_s;
    assert(std::abs(start.speed_mps - static_cast<float>(expected_speed)) < 0.5f);
    assert(start.direction_deg < 360U);
    // Orbit stays within radius of the placed point.
    const double north_m = (static_cast<double>(start.latitude_e7) - probe.center_lat_e7) / 1e7 * 111194.9;
    const double east_m = (static_cast<double>(start.longitude_e7) - probe.center_lon_e7) / 1e7 *
                          111194.9 * std::cos(40.0 * 3.141592653589793 / 180.0);
    const double distance = std::sqrt(north_m * north_m + east_m * east_m);
    assert(std::abs(distance - probe.orbit_radius_m) < 5.0);

    // --- Equirectangular offset + Mercator inverse --------------------------
    const auto shifted = offset_meters_to_lat_lon(400000000, -50000000, 0.0, 111194.9);
    assert(shifted.valid && std::abs(shifted.latitude_e7 - 410000000) < 10);  // +1 degree north
    const auto world = 256.0 * (1u << 16);
    const double latitude = 40.0 * 3.141592653589793 / 180.0;
    const double center_x = world * ((-5.0) + 180.0) / 360.0;
    const double center_y = world * (1.0 - std::asinh(std::tan(latitude)) / 3.141592653589793) / 2.0;
    const auto back = pixel_to_lat_lon(center_x, center_y, kMapViewport / 2, kMapViewport / 2, 16);
    assert(back.valid);
    assert(std::abs(back.latitude_e7 - 400000000) < 20);
    assert(std::abs(back.longitude_e7 + 50000000) < 20);
    const auto east = pixel_to_lat_lon(center_x, center_y, kMapViewport / 2 + 40, kMapViewport / 2, 16);
    assert(east.valid && east.longitude_e7 > back.longitude_e7);
    const auto north = pixel_to_lat_lon(center_x, center_y, kMapViewport / 2, kMapViewport / 2 - 40, 16);
    assert(north.valid && north.latitude_e7 > back.latitude_e7);

    // Scatter points stay within the current 104 px map viewport. A tighter
    // zoom produces a smaller geographic spread for the same pixel draw.
    std::set<std::pair<int32_t, int32_t>> scattered;
    for (int i = 0; i < 5; ++i) {
        const auto spot = random_visible_point(center_x, center_y, 16, rng_next);
        assert(spot.valid);
        const double spot_lon = static_cast<double>(spot.longitude_e7) / 1e7;
        const double spot_lat = static_cast<double>(spot.latitude_e7) / 1e7 *
                                3.141592653589793 / 180.0;
        const double px = world * (spot_lon + 180.0) / 360.0 - center_x + 52.0;
        const double py = world * (1.0 - std::asinh(std::tan(spot_lat)) /
                          3.141592653589793) / 2.0 - center_y + 52.0;
        assert(px >= 7.5 && px <= 95.5 && py >= 7.5 && py <= 95.5);
        scattered.emplace(spot.latitude_e7, spot.longitude_e7);
    }
    assert(scattered.size() == 5);
    const auto wide = random_visible_point(center_x / 8.0, center_y / 8.0, 13, rng_zero);
    const auto tight = random_visible_point(center_x * 8.0, center_y * 8.0, 19, rng_zero);
    assert(wide.valid && tight.valid);
    assert(std::abs(wide.latitude_e7 - 400000000) >
           32 * std::abs(tight.latitude_e7 - 400000000));

    // --- Beacon layout ------------------------------------------------------
    const FakeDrone drone = make_drone(407397500, -74008700);
    const auto telemetry = compute_telemetry(drone, drone.started_ms + 1000U);
    std::array<uint8_t, kRadiotapLength + kMaxFrameLength> frame{};
    const uint64_t timestamp_us = 1234567890123ULL;
    const size_t length = build_monitor_frame(drone, telemetry, timestamp_us,
                                              frame.data(), frame.size());
    assert(length > kRadiotapLength && length <= frame.size());
    const uint8_t kRadiotap[8] = {0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(std::memcmp(frame.data(), kRadiotap, 8) == 0);
    const uint8_t* beacon = frame.data() + kRadiotapLength;
    assert(beacon[0] == 0x80);  // beacon frame control
    for (int i = 0; i < 6; ++i) assert(beacon[4 + i] == 0xFF);  // broadcast
    assert(std::memcmp(beacon + 10, drone.mac, 6) == 0);        // addr2 = drone MAC
    // SSID "rid:" + UAS ID right after the 36-byte management header.
    assert(beacon[36] == 0x00 && beacon[37] == 4 + 11);
    assert(std::memcmp(beacon + 38, "rid:", 4) == 0);
    assert(std::memcmp(beacon + 42, drone.uas_id, 11) == 0);
    // DS set carries the RID channel (6).
    const int oui = find_subsequence(frame.data(), length,
        reinterpret_cast<const uint8_t*>("\xFA\x0B\xBC\x0D"), 4);
    assert(oui > 0);
    assert(frame[oui + 4] == drone.message_counter);
    assert((frame[oui + 5] >> 4) == 0xF);  // message pack
    assert(frame[oui + 6] == 25 && frame[oui + 7] == 3);
    const uint8_t* basic = frame.data() + oui + 8;
    assert((basic[0] >> 4) == 0);  // Basic ID
    assert(std::memcmp(basic + 2, drone.uas_id, 11) == 0);
    const uint8_t* location = basic + 25;
    assert((location[0] >> 4) == 1);  // Location
    assert(read_i32_le(location + 5) == telemetry.latitude_e7);
    assert(read_i32_le(location + 9) == telemetry.longitude_e7);
    assert((location[1] & 0x04) != 0);  // height-type flag (as in the firmware port)
    const uint8_t* system = location + 25;
    assert((system[0] >> 4) == 4);  // System
    assert(read_i32_le(system + 2) == drone.center_lat_e7);   // operator = placed point
    assert(read_i32_le(system + 6) == drone.center_lon_e7);
    // Timestamp round-trips big-endian in the beacon body (TSF at 24..31).
    uint64_t embedded = 0;
    for (int i = 0; i < 8; ++i) embedded |= static_cast<uint64_t>(beacon[24 + i]) << (8 * (7 - i));
    assert(embedded == timestamp_us);
    // Capacity guards.
    assert(build_monitor_frame(drone, telemetry, timestamp_us, frame.data(), frame.size() - 1) == 0);
    assert(build_monitor_frame(drone, telemetry, timestamp_us, nullptr, frame.size()) == 0);

    std::puts("rid_broadcast_test: all assertions passed");
    return 0;
}
