// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform::wireless {

struct KarmaEvidence {
    std::string raw_ssid;
    std::string display_ssid;
    std::string last_station;
    std::uint32_t requests{};
    int source_frequency_mhz{};
    bool wildcard{};
};

struct KarmaPlan {
    KarmaEvidence evidence;
    int channel{};
    std::string error;
};

// Builds the passive-inventory plan only. AP startup is not proof that any
// authorized test client will associate with the selected SSID.
KarmaPlan build_karma_plan(const KarmaEvidence& evidence,
                           const std::vector<int>& supported_channels);

} // namespace platform::wireless
