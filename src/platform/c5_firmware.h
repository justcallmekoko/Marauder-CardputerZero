// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string>
#include <vector>

namespace platform::c5firmware {
struct Result {
    std::string state, message, latest, version;
    std::vector<std::string> cached, ports;
};
Result run(const std::string& operation, const std::string& target,
           const std::string& version = {}, const std::string& port = {},
           const std::string& mode = {});
std::string progress();
}
