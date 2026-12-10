// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace platform::ble_attack {

enum class Kind {
    SwiftPair,
    SourApple,
    AppleJuice,
    Samsung,
    GoogleFastPair,
    Flipper,
};

struct Advertisement {
    std::array<std::uint8_t, 6> random_address{};
    std::vector<std::uint8_t> data;
};

class Generator {
public:
    explicit Generator(std::uint64_t seed);
    Advertisement next(Kind kind);

private:
    std::uint32_t bounded(std::uint32_t upper);
    std::uint8_t byte();
    std::string_view random_name(std::array<char, 11>& storage, std::size_t max_length);
    std::uint64_t state_;
};

struct SessionRequest {
    Kind kind{Kind::SwiftPair};
    std::uint32_t seconds{30};
    std::uint32_t rotations{120};
    std::uint32_t interval_ms{250};
};

inline constexpr std::uint32_t kMaxSessionSeconds = 30;
inline constexpr std::uint32_t kMaxSessionRotations = 120;
inline constexpr std::uint32_t kMinRotationIntervalMs = 250;

const char* label(Kind kind);
bool valid_advertisement(const std::vector<std::uint8_t>& data);
bool valid_session_request(const SessionRequest& request);

} // namespace platform::ble_attack
