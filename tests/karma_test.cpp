// SPDX-License-Identifier: AGPL-3.0-only
#include "karma.h"

using namespace platform::wireless;

int main() {
    KarmaEvidence evidence{std::string("Lab\0Net", 7), "Lab?Net",
                           "02:00:00:00:00:01", 7, 2437, false};
    auto plan = build_karma_plan(evidence, {1, 6, 11});
    if (!plan.error.empty() || plan.channel != 6 || plan.evidence.raw_ssid != evidence.raw_ssid ||
        plan.evidence.display_ssid != "Lab?Net" || plan.evidence.requests != 7 ||
        plan.evidence.last_station != "02:00:00:00:00:01") return 1;
    plan = build_karma_plan(evidence, {1, 11});
    if (!plan.error.empty() || plan.channel != 1) return 2;
    evidence.wildcard = true;
    if (build_karma_plan(evidence, {6}).error.empty()) return 3;
    evidence.wildcard = false; evidence.raw_ssid.clear();
    if (build_karma_plan(evidence, {6}).error.empty()) return 4;
    evidence.raw_ssid.assign(33, 'x');
    if (build_karma_plan(evidence, {6}).error.empty()) return 5;
    evidence.raw_ssid = "named";
    if (build_karma_plan(evidence, {}).error.empty()) return 6;
    return 0;
}
