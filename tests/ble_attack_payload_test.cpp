// SPDX-License-Identifier: AGPL-3.0-only
#include "ble_attack_payload.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>
#include <vector>

using platform::ble_attack::Advertisement;
using platform::ble_attack::Generator;
using platform::ble_attack::Kind;

namespace {
int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "check failed at line " << line << ": " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

std::uint16_t company(const Advertisement& item) {
    for (std::size_t i = 0; i + 3 < item.data.size();) {
        const auto length = item.data[i];
        if (item.data[i + 1] == 0xff) {
            return item.data[i + 2] | (std::uint16_t(item.data[i + 3]) << 8);
        }
        i += length + 1;
    }
    return 0xffff;
}

struct Golden {
    Kind kind;
    std::vector<std::uint8_t> data;
};
} // namespace

int main() {
    constexpr std::uint64_t seed = 0x123456789abcdef0ULL;
    const std::array<std::uint8_t, 6> golden_address{0x02, 0x6f, 0xe5, 0x5d, 0x4d, 0x4e};
    const std::array golden{
        Golden{Kind::SwiftPair, {0x08, 0xff, 0x06, 0x00, 0x03, 0x00, 0x80, 0x7a, 0x4f}},
        Golden{Kind::SourApple, {0x0a, 0xff, 0x4c, 0x00, 0x0f, 0x05, 0xc0, 0x1e, 0x51, 0x82, 0x66}},
        Golden{Kind::AppleJuice, {0x0a, 0xff, 0x4c, 0x00, 0x0f, 0x05, 0xc0, 0x1e, 0x51, 0x82, 0x66}},
        Golden{Kind::Samsung, {0x0e, 0xff, 0x75, 0x00, 0x01, 0x00, 0x02, 0x00, 0x01, 0x01, 0xff, 0x00, 0x00, 0x43, 0x20}},
        Golden{Kind::GoogleFastPair, {0x03, 0x03, 0x2c, 0xfe, 0x06, 0x16, 0x2c, 0xfe, 0x00, 0xb7, 0x27, 0x02, 0x0a, 0xd9}},
        Golden{Kind::Flipper, {0x02, 0x01, 0x06, 0x06, 0x09, 0x4e, 0x7a, 0x6f, 0x75, 0x6f, 0x03, 0x02, 0x82, 0x30, 0x02, 0x0a, 0x00, 0x09, 0xff, 0xba, 0x0f, 0x4c, 0x75, 0x67, 0x26, 0xe1, 0x80}},
    };
    for (const auto& expected : golden) {
        Generator generator(seed);
        const auto item = generator.next(expected.kind);
        CHECK(item.random_address == golden_address);
        CHECK(item.data == expected.data);
        CHECK(platform::ble_attack::valid_advertisement(item.data));
        CHECK(std::string(platform::ble_attack::label(expected.kind)) != "Unknown");
    }

    Generator first(seed), repeat(seed);
    for (const auto& expected : golden) {
        const auto one = first.next(expected.kind);
        const auto two = repeat.next(expected.kind);
        CHECK(one.data == two.data);
        CHECK(one.random_address == two.random_address);
        CHECK((one.random_address[0] & 0x03) == 0x02);
        CHECK(one.data.size() <= 31);
    }

    Generator formats(7);
    CHECK(company(formats.next(Kind::SwiftPair)) == 0x0006);
    CHECK(company(formats.next(Kind::SourApple)) == 0x004c);
    CHECK(company(formats.next(Kind::Samsung)) == 0x0075);
    const auto google = formats.next(Kind::GoogleFastPair);
    CHECK(google.data.size() == 14 && google.data[1] == 0x03 && google.data[2] == 0x2c && google.data[3] == 0xfe);
    const auto flipper = formats.next(Kind::Flipper);
    CHECK(company(flipper) == 0x0fba);
    CHECK(flipper.data[5] >= 'A' && flipper.data[5] <= 'Z');
    for (std::size_t i = 6; i < 10; ++i) CHECK(flipper.data[i] >= 'a' && flipper.data[i] <= 'z');

    std::set<std::vector<std::uint8_t>> apple_payloads;
    Generator variety(42);
    for (int i = 0; i < 256; ++i) apple_payloads.insert(variety.next(Kind::SourApple).data);
    CHECK(apple_payloads.size() > 32);
    bool action = false, device = false;
    for (const auto& payload : apple_payloads) {
        action |= payload.size() == 11;
        device |= payload.size() == 21;
    }
    CHECK(action && device);

    constexpr std::array kinds{Kind::SwiftPair, Kind::SourApple, Kind::AppleJuice,
                               Kind::Samsung, Kind::GoogleFastPair, Kind::Flipper};
    for (std::uint64_t generated_seed = 1; generated_seed <= 10000; ++generated_seed) {
        Generator generated(generated_seed);
        for (const auto kind : kinds) {
            const auto item = generated.next(kind);
            CHECK(platform::ble_attack::valid_advertisement(item.data));
            CHECK(item.data.size() <= 31);
            CHECK((item.random_address[0] & 0x03) == 0x02);
            for (std::size_t i = 1; i < item.random_address.size(); ++i) CHECK(item.random_address[i] < 255);
        }
    }

    CHECK(!platform::ble_attack::valid_advertisement({}));
    CHECK(!platform::ble_attack::valid_advertisement({0x02, 0xff}));
    CHECK(!platform::ble_attack::valid_advertisement(std::vector<std::uint8_t>(32, 1)));

    using platform::ble_attack::SessionRequest;
    CHECK(platform::ble_attack::valid_session_request(SessionRequest{}));
    CHECK(!platform::ble_attack::valid_session_request({Kind::SwiftPair, 0, 1, 250}));
    CHECK(!platform::ble_attack::valid_session_request({Kind::SwiftPair, 31, 120, 250}));
    CHECK(!platform::ble_attack::valid_session_request({Kind::SwiftPair, 30, 121, 250}));
    CHECK(!platform::ble_attack::valid_session_request({Kind::SwiftPair, 30, 120, 249}));
    CHECK(platform::ble_attack::valid_session_request({Kind::SwiftPair, 1, 5, 250}));
    CHECK(platform::ble_attack::valid_session_request({Kind::SwiftPair, 1, 1, 5000}));
    CHECK(!platform::ble_attack::valid_session_request({static_cast<Kind>(255), 1, 1, 250}));
    return failures == 0 ? 0 : 1;
}
