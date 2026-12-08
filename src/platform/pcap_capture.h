// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include <mutex>
#include "raw_wifi.h"

namespace platform::pcap {

enum class Category { All, Handshake, AccessPoint, Station, Raw, Other };
enum class HandshakeStatus { NotApplicable, Complete, NotSeen, Unverified };
struct FileInfo {
    std::string name;
    std::uintmax_t bytes{};
    std::string modified;
    Category category{Category::Other};
    HandshakeStatus handshake{HandshakeStatus::NotApplicable};
};

enum class Scope { All, AccessPoint, Station, Handshake };
struct Filter {
    Scope scope{Scope::All};
    std::string mac;
    int frequency_mhz{};
    std::string station;
};

enum class HandshakePacket { Ignore, Beacon, Eapol };
struct HandshakeObservation {
    HandshakePacket kind{HandshakePacket::Ignore};
    platform::wireless::EapolEvidence evidence;
    std::string station;
    bool client_transmitted{};
    bool pmkid{};
};
struct HandshakeCoherence {
    void observe(const HandshakeObservation& observation);
    bool complete() const { return coherent_complete; }
    bool have_m1{}, have_m2{}, have_m3{}, coherent_complete{};
    std::uint64_t replay{};
    std::array<uint8_t, 32> anonce{};
};
enum class HandshakeDecision { Continue, Error, Complete, Timeout };
HandshakeDecision handshake_decision(bool failed, bool complete, unsigned elapsed_seconds,
                                     unsigned limit_seconds = 120);
enum class HandshakeArmDecision { Continue, Pause, Error, Complete };
HandshakeArmDecision handshake_arm_decision(bool failed, bool complete, std::uint64_t accepted_frames,
                                             unsigned granted_frames, unsigned elapsed_seconds,
                                             unsigned granted_seconds = 120);
bool handshake_arm_deadline_safe(unsigned elapsed_ms, unsigned granted_seconds,
                                 unsigned margin_ms) noexcept;
HandshakeObservation inspect_handshake_packet(const uint8_t* data, std::size_t length,
                                              const Filter& filter);

bool matches_packet(const uint8_t* data, std::size_t length, const Filter& filter);

std::filesystem::path directory();
std::vector<FileInfo> list_files();

class Writer {
public:
    Writer() = default;
    ~Writer();
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    Writer(Writer&& other) noexcept;
    Writer& operator=(Writer&& other) noexcept;
    bool open(const std::filesystem::path& path);
    bool append(const uint8_t* data, std::size_t length, std::uint64_t timestamp_us);
    bool flush();
    bool close();
    bool good() const { return fd_ >= 0; }
private:
    int fd_{-1};
};

struct StopResult {
    bool ok{};
    std::string path;
    std::string error;
    std::uint64_t frames{};
};

struct HandshakeTargetSummary {
    std::string station;
    std::uint64_t epoch{};
    unsigned seen_mask{};
    bool complete{};
    std::string completion_station;
    std::uint64_t completion_epoch{};
    std::uint64_t frames{}, beacons{}, eapol_frames{};
    bool pmkid_seen{};
    std::uint64_t pmkid_frames{};
    bool target_complete{};
};

class Capture {
public:
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
    Capture() = default;
    std::string start(int socket, unsigned reserve_mib, Filter filter = {});
    std::string stop();
    StopResult finalize();
    bool active() const { return active_; }
    std::uint64_t frames() const { return frames_; }
    std::string path() const;
    Filter filter() const;
    bool switch_handshake_target(const std::string& station);
    std::uint64_t target_epoch() const;
    std::string handshake_completion_target() const;
    HandshakeTargetSummary handshake_target_summary() const;
    unsigned handshake_seen_mask() const { return handshake_target_summary().seen_mask; }
    bool handshake_complete() const { return handshake_target_summary().complete; }
    bool failed() const { return failed_; }
    std::uint64_t beacons() const { return beacons_; }
    std::uint64_t eapol_frames() const { return eapol_frames_; }
    std::uint64_t pmkid_frames() const { return pmkid_frames_; }
    std::string take_error();
    void reset_summary();
private:
    std::atomic<bool> stop_{false}, active_{false}, failed_{false};
    std::atomic<std::uint64_t> frames_{0};
    std::atomic<std::uint64_t> beacons_{0}, eapol_frames_{0}, pmkid_frames_{0};
    std::thread thread_;
    std::string path_, temporary_path_, error_;
    StopResult stop_result_;
    Filter filter_;
    struct HandshakeTargetState {
        std::string station;
        std::uint64_t epoch{};
        bool complete{};
        std::string completion_station;
        std::uint64_t completion_epoch{};
    } handshake_target_;
    struct StationHandshakeState {
        unsigned seen_mask{};
        bool pmkid_seen{};
        HandshakeCoherence coherence;
    };
    std::map<std::string, StationHandshakeState> handshake_stations_;
    mutable std::mutex lifecycle_mutex_, data_mutex_;
};

} // namespace platform::pcap
