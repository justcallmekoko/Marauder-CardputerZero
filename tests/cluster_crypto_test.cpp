// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_crypto.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>

namespace {
std::vector<uint8_t> hex_bytes(const char* hex) {
    std::vector<uint8_t> out;
    const std::string text(hex);
    assert(text.size() % 2 == 0);
    for (std::size_t i = 0; i < text.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));
    return out;
}
}

int main() {
    using namespace platform::cluster;
    Lmk key{};
    assert(derive_lmk("test-cluster-key", key));
    const auto expected_key = hex_bytes("cb9f7a895540b37edc64d25691fc75ec");
    assert(std::equal(key.begin(), key.end(), expected_key.begin()));

    const Mac source{{0x02, 0x11, 0x22, 0x33, 0x44, 0x55}};
    const Mac destination{{0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    constexpr uint8_t payload[] = {'E', 'N', 'O', 'W', 'h', 'e', 'l', 'l', 'o'};
    auto packet = make_secure_air_frame(source, destination, payload, sizeof(payload),
                                        1, 0x01020304, 0x010203040506, key);
    assert(packet.size() == 12 + 24 + 8 + 15 + sizeof(payload) + 8);
    const auto expected_crypt = hex_bytes(
        "c57f884082d213ec0e3b562d7266720cacaba38b72353770e09d19bc2142a00d");
    assert(std::equal(packet.begin() + 44, packet.end(), expected_crypt.begin()));

    std::vector<uint8_t> body;
    assert(decrypt_secure_action(packet.data() + 12, packet.size() - 12, key, body));
    assert(body.size() == 15 + sizeof(payload));
    assert(std::equal(body.begin() + 15, body.end(), std::begin(payload)));
    AirFrame parsed;
    assert(!parse_air_frame(packet.data(), packet.size(), parsed));
    assert(parse_air_frame(packet.data(), packet.size(), parsed, &key));
    assert(parsed.protected_frame && parsed.source == source &&
           parsed.destination == destination &&
           parsed.packet_number == 0x010203040506 &&
           std::equal(parsed.payload.begin(), parsed.payload.end(), std::begin(payload)));

    // Independent AES-CCM vector with a v2 single-element ESP-NOW header.
    auto v2_packet = packet;
    const auto v2_crypt = hex_bytes(
        "c57f884082d213ec0e3b562d7266710cacaba38b723537708e333a95363f7566");
    std::copy(v2_crypt.begin(), v2_crypt.end(), v2_packet.begin() + 44);
    assert(parse_air_frame(v2_packet.data(), v2_packet.size(), parsed, &key));
    assert(parsed.payload.size() == sizeof(payload) &&
           std::equal(parsed.payload.begin(), parsed.payload.end(), std::begin(payload)));

    packet.back() ^= 0x01;
    assert(!decrypt_secure_action(packet.data() + 12, packet.size() - 12, key, body));
    assert(body.empty());
    packet.back() ^= 0x01;
    Lmk wrong{};
    assert(derive_lmk("wrong-key", wrong));
    assert(!decrypt_secure_action(packet.data() + 12, packet.size() - 12, wrong, body));
    assert(body.empty());
    assert(!parse_air_frame(packet.data(), packet.size(), parsed, &wrong));
    assert(make_secure_air_frame(source, destination, payload, sizeof(payload),
                                 1, 0, 0, key).empty());
}
