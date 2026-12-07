/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace platform::wireless {

enum class CapabilityState {
    Supported,
    Unsupported,
    Unknown,
    Unverified,
};

struct MonitorModeProbe {
    CapabilityState state{CapabilityState::Unknown};
    std::string note;
    std::string bands;
    std::vector<unsigned> frequencies;
};

std::string frequency_bands(const std::string& info);
CapabilityState monitor_mode_from_iw_phy_info(std::string_view output);
MonitorModeProbe probe_monitor_mode(const std::string& phy_name);
// Test seam for timeout behavior; production callers use probe_monitor_mode.
MonitorModeProbe probe_monitor_mode_with_binary(const std::string& phy_name,
                                                const std::string& binary);
struct BoundedProbeTestPeer {
    bool fail_group_signal{};
    unsigned direct_term_signals{};
    unsigned direct_kill_signals{};
    unsigned group_signals_after_ownership_loss{};
    unsigned direct_signals_after_ownership_loss{};
};
MonitorModeProbe probe_monitor_mode_with_binary_for_test(const std::string& phy_name,
    const std::string& binary, BoundedProbeTestPeer& peer);

} // namespace platform::wireless
