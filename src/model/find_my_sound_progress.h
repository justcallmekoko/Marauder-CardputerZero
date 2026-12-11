// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstdint>
#include <string_view>

namespace model {

enum class FindMySoundStage : std::uint8_t { Connect, Service, Command };

constexpr unsigned find_my_sound_stage_index(FindMySoundStage stage) noexcept {
    return static_cast<unsigned>(stage);
}

inline FindMySoundStage advance_find_my_sound_stage(FindMySoundStage current,
                                                     std::string_view message) noexcept {
    FindMySoundStage observed = current;
    if (message == "Discovering sound service" ||
        message.rfind("Discovering AirTag sound ", 0) == 0) {
        observed = FindMySoundStage::Service;
    } else if (message == "Submitting AirTag sound command" ||
               (message.rfind("Writing ", 0) == 0 &&
                message.size() >= 14 &&
                message.substr(message.size() - 14) == " sound command")) {
        observed = FindMySoundStage::Command;
    }
    return find_my_sound_stage_index(observed) > find_my_sound_stage_index(current) ?
        observed : current;
}

} // namespace model
