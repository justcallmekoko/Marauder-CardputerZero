// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstdint>
#include <filesystem>

namespace platform::cluster {

// Reserve CCMP packet numbers on disk before transmission. A process restart
// skips unused numbers from its previous reservation instead of reusing a
// nonce with the same Core MAC and LMK.
class PacketNumbers {
public:
    explicit PacketNumbers(std::filesystem::path path, uint64_t block = 65536);
    uint64_t next(); // 0 means durable reservation failed; do not transmit.

private:
    bool reserve();
    std::filesystem::path path_;
    uint64_t block_{};
    uint64_t current_{};
    uint64_t end_{};
};

} // namespace platform::cluster
