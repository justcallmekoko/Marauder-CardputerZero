// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string>

namespace platform::gps {
struct PowerResult {
    bool success{};
    std::string message;
};

// Runs the unprivileged, ZeroHub-only hardware helper with a fixed command.
PowerResult prepare_backup();
}
