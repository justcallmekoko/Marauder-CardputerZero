// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "bluetooth_adapter_lease.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace platform {

inline constexpr auto kRawHciReadyTimeout = std::chrono::seconds(4);
// Cleanup includes HCI disable/reset plus BlueZ reattach settlement and a stable
// post-restore observation window. Keep it outside the 60-second RF contract.
inline constexpr auto kRawHciTermGrace = std::chrono::seconds(21);
inline constexpr auto kRawHciKillGrace = std::chrono::seconds(24);
inline constexpr auto kRawHciCleanupTimeout = std::chrono::seconds(24);

enum class RawHciUpdateKind { Status, Progress, Done, Error };
enum class RawHciPollKind {
    None, Acquiring, Ready, Progress, Restoring, Completed, ExpectedStop, Failure
};

struct RawHciPollResult {
    RawHciPollKind kind{RawHciPollKind::None};
    std::string message;
    unsigned current{};
    unsigned total{};
    std::string address;
    std::string payload;
    bool empty() const noexcept { return kind == RawHciPollKind::None; }
};

struct RawHciUpdate {
    RawHciUpdateKind kind{RawHciUpdateKind::Error};
    std::string phase;
    std::string message;
    unsigned current{};
    unsigned total{};
    std::string address;
    std::string payload;
    bool restored{};
};

bool parse_raw_hci_update(std::string_view line, RawHciUpdate& update) noexcept;
std::string raw_hci_process_exit_message(bool terminal_reported, bool restored);

class BluetoothRawHciSession {
public:
    BluetoothRawHciSession() = default;
    BluetoothRawHciSession(const BluetoothRawHciSession&) = delete;
    BluetoothRawHciSession& operator=(const BluetoothRawHciSession&) = delete;
    ~BluetoothRawHciSession();

    bool start_apple_juice(const std::string& adapter, const std::string& stable_id,
                           std::uint64_t seed, unsigned seconds, unsigned rotations,
                           unsigned interval_ms);
    void stop();
    RawHciPollResult poll();
    bool active() const noexcept { return socket_ >= 0; }
    bool ready() const noexcept { return ready_; }
    bool restored() const noexcept { return restored_; }

private:
    friend struct BluetoothRawHciSessionTestPeer;
    void finish() noexcept;
    int socket_{-1};
    int child_{-1};
    bool ready_{};
    bool stopping_{};
    bool term_sent_{};
    bool kill_sent_{};
    bool protocol_failed_{};
    bool restored_{};
    bool terminal_reported_{};
    bool ready_timeout_reported_{};
    bool duration_timeout_reported_{};
    unsigned requested_seconds_{};
    std::chrono::steady_clock::time_point started_{};
    std::chrono::steady_clock::time_point ready_deadline_{};
    std::chrono::steady_clock::time_point duration_deadline_{};
    std::chrono::steady_clock::time_point absolute_deadline_{};
    std::chrono::steady_clock::time_point stop_started_{};
    std::string pending_;
    BluetoothAdapterLease adapter_lease_;
};

} // namespace platform
