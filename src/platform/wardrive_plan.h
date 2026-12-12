// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "channel_survey.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

namespace platform::wireless {
struct WardriveRadioPlan {
    std::string stable_id;
    std::vector<unsigned> supported;
    std::vector<unsigned> channels;
};

// Local-radio dwell weighting uses distinct devices seen recently, rather than
// packet volume. Every channel still gets its base dwell on every pass.
class WardriveSmartDwell {
public:
    void observe(unsigned mhz, const std::string& address, std::uint64_t now_ms) {
        if (!mhz || address.empty()) return;
        auto& devices = seen_[mhz];
        if (const auto found = devices.find(address); found != devices.end()) {
            found->second = now_ms;
            return;
        }
        if (devices.size() == 256) {
            const auto oldest = std::min_element(devices.begin(), devices.end(),
                [](const auto& a, const auto& b) { return a.second < b.second; });
            devices.erase(oldest);
        }
        devices.emplace(address, now_ms);
    }

    unsigned dwell_ms(unsigned mhz, unsigned base_ms, std::uint64_t now_ms) {
        if (now_ms - last_prune_ms_ >= 5000) {
            last_prune_ms_ = now_ms;
            for (auto channel = seen_.begin(); channel != seen_.end();) {
                auto& devices = channel->second;
                for (auto device = devices.begin(); device != devices.end();)
                    device = now_ms - device->second > 120000 ? devices.erase(device) : std::next(device);
                channel = devices.empty() ? seen_.erase(channel) : std::next(channel);
            }
        }
        const auto found = seen_.find(mhz);
        if (found == seen_.end()) return base_ms;
        std::size_t highest = 0;
        for (const auto& [frequency, devices] : seen_) {
            (void)frequency;
            highest = std::max(highest, devices.size());
        }
        return highest ? base_ms + static_cast<unsigned>(2ULL * base_ms * found->second.size() / highest) : base_ms;
    }
private:
    std::unordered_map<unsigned, std::unordered_map<std::string, std::uint64_t>> seen_;
    std::uint64_t last_prune_ms_{};
};

inline bool wardrive_priority_channel(unsigned mhz, unsigned profile) {
    const auto channel = channel_number(mhz);
    if (profile == 1) return mhz < 3000 && (channel == 1 || channel == 6 || channel == 11);
    if (profile == 2) return mhz < 3000 && (channel == 1 || channel == 5 || channel == 9 || channel == 13);
    if (profile == 3) return mhz >= 5000 && mhz < 5900 && channel >= 36 && channel <= 48;
    if (profile == 4) return mhz >= 5000 && mhz < 5900 && channel >= 149 && channel <= 161;
    return false;
}

inline std::vector<WardriveRadioPlan> wardrive_channel_blocks(std::vector<WardriveRadioPlan> radios,
                                                               unsigned priority_profile) {
    std::vector<unsigned> all;
    for (auto& radio : radios) {
        std::sort(radio.supported.begin(), radio.supported.end());
        radio.supported.erase(std::unique(radio.supported.begin(), radio.supported.end()), radio.supported.end());
        all.insert(all.end(), radio.supported.begin(), radio.supported.end());
        radio.channels.clear();
    }
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    if (radios.empty()) return radios;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto ideal = std::min(radios.size() - 1, i * radios.size() / all.size());
        std::size_t chosen = radios.size();
        for (std::size_t j = 0; j < radios.size(); ++j) {
            if (!std::binary_search(radios[j].supported.begin(), radios[j].supported.end(), all[i])) continue;
            if (chosen == radios.size() ||
                (j > ideal ? j - ideal : ideal - j) <
                (chosen > ideal ? chosen - ideal : ideal - chosen)) chosen = j;
        }
        if (chosen < radios.size()) radios[chosen].channels.push_back(all[i]);
    }
    // Priority channels get one extra visit per pass; no unsupported channel is introduced.
    for (auto& radio : radios) {
        std::vector<unsigned> preferred;
        for (const auto mhz : radio.channels)
            if (wardrive_priority_channel(mhz, priority_profile)) preferred.push_back(mhz);
        radio.channels.insert(radio.channels.end(), preferred.begin(), preferred.end());
    }
    return radios;
}
}
