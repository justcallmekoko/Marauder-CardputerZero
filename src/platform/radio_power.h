// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "bluetooth_adapter_lease.h"
#include <string>
#include <vector>
#include <mutex>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>

namespace platform {
inline constexpr unsigned kMaxAttackSeconds = 300;
inline constexpr unsigned kMaxAttackFrames = 4096;
inline constexpr unsigned kHandshakeAttackFrames = 1440;
inline constexpr int kMonitorRequestTimeoutMs = 3000;
inline constexpr unsigned kHandshakeArmDeadlineMarginMs = kMonitorRequestTimeoutMs + 500;
inline constexpr int kMonitorStartupTimeoutMs = 15000;
inline constexpr int kMonitorReapGraceMs = 500;
inline constexpr int kMonitorRestoreGraceMs = 5000;
// Longest attack worker path is tune + begin + cleanup (3 requests).
inline constexpr int kMonitorTaskMaxMs = 10000;
inline constexpr int kAttackShutdownMaxMs = 14000;

// Accepts only canonical `SENT <n>` or `PARTIAL <n>` replies. The count must
// be ASCII decimal without leading zeroes, fit in unsigned, and agree with
// expected (`SENT == expected`, `PARTIAL < expected`).
bool parse_transmit_reply(std::string_view reply, unsigned expected,
                          unsigned& accepted, bool& partial) noexcept;
// Accepts only canonical `ATTACK <seconds> <frames>` helper grants.
bool parse_attack_grant(std::string_view reply, unsigned& seconds,
                        unsigned& frames) noexcept;

struct RadioDevice {
    std::string id, kind, name, location, product, driver, detail, state, bands;
};
struct RadioInventory {
    std::string message;
    std::vector<RadioDevice> devices;
};
struct MonitorIdentity {
    std::string stable_id;
    std::string interface_name;
    std::string ifindex;
    std::string permanent_mac;
    std::string device_path;
    std::string phy_path;
    bool recovery_only{};

    bool operator==(const MonitorIdentity& other) const noexcept {
        return stable_id == other.stable_id && interface_name == other.interface_name &&
               ifindex == other.ifindex && permanent_mac == other.permanent_mac &&
               device_path == other.device_path && phy_path == other.phy_path;
    }
};
struct MonitorHealth {
    bool ready{};
    bool child_alive{};
    bool control_ready{};
    MonitorIdentity identity;
    std::uint64_t generation{};
};
struct MonitorCaptureResult {
    int fd{-1};
    std::string error;
    bool recoverable{};
};
enum class MonitorRecoveryGate { Ready, Restart, StableMismatch, ManagedOrConnected, Busy };
MonitorRecoveryGate monitor_recovery_gate(std::string_view selected_stable_id,
                                          std::string_view live_stable_id, bool monitor_on,
                                          bool connected, bool busy, const MonitorHealth& health,
                                          const MonitorIdentity& expected) noexcept;
bool monitor_generation_current(std::uint64_t completed, std::uint64_t current) noexcept;
class MonitorSession {
public:
    MonitorSession() = default;
    MonitorSession(const MonitorSession&) = delete;
    MonitorSession& operator=(const MonitorSession&) = delete;
    ~MonitorSession();
    std::string start(const std::string& name);
    std::string start(MonitorIdentity identity, int startup_timeout_ms = kMonitorRequestTimeoutMs);
    std::string stop(int graceful_wait_ms = kMonitorReapGraceMs);
    MonitorHealth health();
    std::string tune(unsigned mhz);
    std::string begin_attack(unsigned seconds, unsigned frame_budget);
    std::string begin_handshake();
    std::string renew_handshake();
    std::string finish_handshake();
    std::string end_attack();
    std::string deauthenticate(const std::string& bssid, const std::string& target, unsigned rounds = 3);
    std::string handshake_deauthenticate(const std::string& bssid, const std::string& target,
                                         unsigned rounds = 3);
    std::string channel_switch(const std::string& bssid, const std::string& ssid,
                               unsigned source_frequency_mhz, unsigned target_frequency_mhz,
                               unsigned beacon_interval, unsigned capability, unsigned rounds = 3);
    int capture_socket();
    MonitorCaptureResult capture();
    static bool recoverable_control_failure(std::string_view error) noexcept;
private:
    friend struct MonitorSessionTestPeer;
    std::string request_line(const std::string& command, int timeout_ms = kMonitorRequestTimeoutMs);
    void poison_channel() noexcept;
    std::string stop_locked(int graceful_wait_ms = kMonitorReapGraceMs);
    bool reap_child_bounded(int& status, int graceful_wait_ms) noexcept;
    int channel_{-1}, child_{-1};
    MonitorIdentity identity_;
    std::uint64_t generation_{};
    std::mutex mutex_;
};

class GpsSession {
public:
    GpsSession() = default;
    GpsSession(const GpsSession&) = delete;
    GpsSession& operator=(const GpsSession&) = delete;
    ~GpsSession();
    bool start(const std::string& id);
    void stop();
    std::string poll();
    bool position(int32_t& latitude_e7, int32_t& longitude_e7) const;
private:
    int socket_{-1};
    int child_{-1};
    std::string pending_;
    int32_t latitude_e7_{}, longitude_e7_{};
    bool position_valid_{};
    std::chrono::steady_clock::time_point position_time_{};
};
struct BluetoothObservation {
    std::string address, name, address_type;
    int rssi{-128};
    std::string manufacturer_data, service_data, advertising_data, uuids;
    std::string raw_ad;
};
class BluetoothHciSession {
public:
    BluetoothHciSession() = default;
    BluetoothHciSession(const BluetoothHciSession&) = delete;
    BluetoothHciSession& operator=(const BluetoothHciSession&) = delete;
    ~BluetoothHciSession();
    bool start(const std::string& adapter);
    void stop();
    std::vector<BluetoothObservation> poll(std::string& status);
    bool active() const { return socket_ >= 0; }
    bool ready() const { return ready_; }
private:
    int socket_{-1}, child_{-1};
    bool ready_{};
    std::chrono::steady_clock::time_point started_{};
    std::string pending_;
};
class BluetoothSession {
public:
    BluetoothSession() = default;
    BluetoothSession(const BluetoothSession&) = delete;
    BluetoothSession& operator=(const BluetoothSession&) = delete;
    ~BluetoothSession();
    bool start(const std::string& adapter, bool le_only = false);
    void stop();
    std::vector<BluetoothObservation> poll(std::string& status);
    bool active() const { return socket_ >= 0; }
private:
    int socket_{-1}, child_{-1};
    std::string pending_;
};

class BluetoothAdvertiseSession {
public:
    BluetoothAdvertiseSession() = default;
    BluetoothAdvertiseSession(const BluetoothAdvertiseSession&) = delete;
    BluetoothAdvertiseSession& operator=(const BluetoothAdvertiseSession&) = delete;
    ~BluetoothAdvertiseSession();
    bool start(const std::string& adapter, const std::string& stable_id,
               const std::string& swift_name);
    void stop();
    std::string poll();
    bool active() const { return socket_ >= 0; }
    bool ready() const { return ready_; }
private:
    int socket_{-1}, child_{-1};
    bool ready_{};
    bool stopping_{}, term_sent_{}, kill_sent_{};
    std::chrono::steady_clock::time_point stop_started_{};
    std::string pending_;
    BluetoothAdapterLease adapter_lease_;
    void finish_stop();
};

class BluetoothFindMySoundSession {
public:
    BluetoothFindMySoundSession() = default;
    BluetoothFindMySoundSession(const BluetoothFindMySoundSession&) = delete;
    BluetoothFindMySoundSession& operator=(const BluetoothFindMySoundSession&) = delete;
    ~BluetoothFindMySoundSession();
    bool start(const std::string& adapter, const std::string& stable_id,
               const std::string& address, const std::string& address_type,
               bool direct_airtag);
    std::string stop();
    std::string poll();
    bool active() const { return socket_ >= 0; }
    const std::string& last_progress() const noexcept { return last_progress_; }
private:
    friend struct BluetoothFindMySoundSessionTestPeer;
    int socket_{-1}, child_{-1};
    std::string pending_, terminal_status_, last_progress_;
    BluetoothAdapterLease adapter_lease_;
    std::string ingest_output(std::string_view bytes);
    std::string drain_output();
    void finish_stop();
};
bool is_airtag_advertisement(std::string_view manufacturer_data);
bool accumulate_airtag_evidence(bool prior, std::string_view manufacturer_data) noexcept;
bool is_findmy_submission_uncertain(std::string_view status) noexcept;
bool is_findmy_accepted_status(std::string_view status) noexcept;
bool is_findmy_cleanup_warning(std::string_view status) noexcept;
bool preserve_findmy_stop_status(std::string_view status) noexcept;
std::string findmy_cancel_status(std::string_view helper_status, bool timed_out);
std::string begin_radio_session();
void end_radio_session(const std::string& directory);
RadioInventory read_radios(std::string id, bool enable, const std::string& directory,
                           bool restore_saved = true);
}
