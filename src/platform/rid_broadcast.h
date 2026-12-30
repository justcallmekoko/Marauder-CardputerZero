// SPDX-License-Identifier: AGPL-3.0-only
// Fake Remote ID fleet model + ASTM Wi-Fi RID beacon builder, ported from the
// ESP32 Marauder firmware transmitter (pure C++, no sockets here). The
// viewmodel owns the fleet, the ~1 Hz transmit thread, and the capture socket.
#pragma once

#include <cstddef>
#include <cstdint>

namespace platform::ridtx {

inline constexpr uint8_t kMaxDrones = 8;
inline constexpr uint8_t kRidChannel = 6;
inline constexpr uint32_t kRidFrequencyMhz = 2437;
inline constexpr size_t kMaxFrameLength = 200;
inline constexpr size_t kRadiotapLength = 8;

typedef uint32_t (*RngFn)(void);

struct FakeDrone {
    bool in_use = false;
    char uas_id[21] = {0};
    uint8_t mac[6] = {0};
    int32_t center_lat_e7 = 0;  // User-placed point: orbit center + operator pos
    int32_t center_lon_e7 = 0;
    float orbit_radius_m = 0.0f;  // Random horizontal orbit radius
    float orbit_period_s = 0.0f;  // Random revolution period
    float phase_rad = 0.0f;       // Random start angle
    float altitude_geo_m = 0.0f;  // Random geometric altitude (AGL assumed)
    uint32_t started_ms = 0;
    uint16_t sequence = 0;
    uint8_t message_counter = 0;
};

struct Telemetry {
    int32_t latitude_e7 = 0;
    int32_t longitude_e7 = 0;
    uint16_t direction_deg = 0;
    float speed_mps = 0.0f;
};

// Random identity: "RX-" + 8 uppercase alphanumerics; locally administered
// random MAC.
void random_identity(FakeDrone& drone, RngFn rng);

// Fleet management. add_drone places a new drone at the given coordinate
// with random identity and random flight parameters. Returns false when the
// fleet is full; index receives the new slot.
bool add_drone(FakeDrone* fleet, size_t* count, size_t capacity,
               int32_t center_lat_e7, int32_t center_lon_e7,
               uint32_t now_ms, RngFn rng, size_t* index);
bool remove_drone_at(FakeDrone* fleet, size_t* count, size_t capacity,
                     size_t index);
void clear_fleet(FakeDrone* fleet, size_t* count, size_t capacity);

// Deterministic circular-orbit position at now_ms. Also fills tangential
// course and constant orbital speed.
Telemetry compute_telemetry(const FakeDrone& drone, uint32_t now_ms);

// Build an 802.11 management beacon carrying ASTM Wi-Fi RID (VSE OUI
// FA:0B:BC, message pack with Basic ID, Location, and System). Returns the
// frame length or 0 on error. frame must hold kMaxFrameLength bytes.
size_t build_beacon(const FakeDrone& drone, const Telemetry& telemetry,
                    uint8_t channel, uint64_t timestamp_us, uint8_t* frame,
                    size_t capacity);

// Beacon prefixed with the 8-byte null radiotap header the Linux monitor
// socket expects, written into out (needs kRadiotapLength + kMaxFrameLength).
size_t build_monitor_frame(const FakeDrone& drone, const Telemetry& telemetry,
                           uint64_t timestamp_us, uint8_t* out, size_t capacity);

// Local equirectangular offset in meters -> WGS84 1e7 coordinate.
struct LatLng {
    int32_t latitude_e7 = 0;
    int32_t longitude_e7 = 0;
    bool valid = false;
};
LatLng offset_meters_to_lat_lon(int32_t origin_lat_e7, int32_t origin_lon_e7,
                                double east_meters, double north_meters);

// Inverse Mercator for the tile map: viewport pixel (px, py) inside the
// kMapViewport-pixel box centered on (center_x, center_y) world pixels at
// zoom -> 1e7 coordinate. World-x wraps so the cursor near the antimeridian
// still places.
inline constexpr int kMapViewport = 104;
LatLng pixel_to_lat_lon(double center_x, double center_y, int px, int py,
                        unsigned zoom);

// Pick an orbit center inside the visible map, leaving a small edge inset.
// The map center is the current GPS position projected at the selected zoom.
LatLng random_visible_point(double center_x, double center_y, unsigned zoom, RngFn rng);

}  // namespace platform::ridtx
