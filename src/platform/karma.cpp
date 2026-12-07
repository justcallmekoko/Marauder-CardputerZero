// SPDX-License-Identifier: AGPL-3.0-only
#include "karma.h"

#include <algorithm>

namespace platform::wireless {
namespace {
int channel_for_frequency(int mhz) {
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472 && (mhz - 2407) % 5 == 0) return (mhz - 2407) / 5;
    if (mhz >= 5160 && mhz <= 5885 && (mhz - 5000) % 5 == 0) return (mhz - 5000) / 5;
    return 0;
}
}

KarmaPlan build_karma_plan(const KarmaEvidence& evidence,
                           const std::vector<int>& supported_channels) {
    KarmaPlan plan;
    plan.evidence = evidence;
    if (evidence.wildcard || evidence.raw_ssid.empty()) {
        plan.error = "Karma requires one named probe-request SSID";
        return plan;
    }
    if (evidence.raw_ssid.size() > 32) {
        plan.error = "Karma SSID exceeds 32 bytes";
        return plan;
    }
    if (supported_channels.empty()) {
        plan.error = "Selected adapter has no supported AP channel";
        return plan;
    }
    const int observed = channel_for_frequency(evidence.source_frequency_mhz);
    const auto found = std::find(supported_channels.begin(), supported_channels.end(), observed);
    plan.channel = found == supported_channels.end() ? supported_channels.front() : observed;
    return plan;
}

} // namespace platform::wireless
