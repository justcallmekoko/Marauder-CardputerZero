// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_protocol.h"
#include "cluster_crypto.h"
#include "c5_protocol/DeliveryObservation.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace platform::cluster {
namespace {
constexpr uint8_t Oui[] = {0x18, 0xfe, 0x34};
unsigned le16(const uint8_t* p) { return unsigned(p[0]) | (unsigned(p[1]) << 8); }
uint32_t le32(const uint8_t* p) {
    return uint32_t(le16(p)) | (uint32_t(le16(p + 2)) << 16);
}
void put16(uint8_t* p, uint16_t value) {
    p[0] = uint8_t(value); p[1] = uint8_t(value >> 8);
}
void put32(uint8_t* p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(value >> (8 * i));
}
std::size_t align(std::size_t value, std::size_t width) {
    return (value + width - 1) & ~(width - 1);
}
int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
}

bool parse_mac(const std::string& text, Mac& mac) {
    if (text.size() != 17) return false;
    Mac parsed{};
    for (unsigned i = 0; i < 6; ++i) {
        if (i && text[i * 3 - 1] != ':') return false;
        const int high = hex(text[i * 3]), low = hex(text[i * 3 + 1]);
        if (high < 0 || low < 0) return false;
        parsed[i] = uint8_t((high << 4) | low);
    }
    mac = parsed;
    return true;
}

std::string mac_string(const Mac& mac) {
    char text[18]{};
    std::snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

bool parse_air_frame(const uint8_t* bytes, std::size_t length, AirFrame& frame,
                     const Lmk* lmk) {
    frame = {};
    if (!bytes || length < 8 || bytes[0] != 0) return false;
    const auto rt_length = le16(bytes + 2);
    if (rt_length < 8 || rt_length + 39 > length) return false;
    std::size_t present_end = 4;
    uint32_t first{};
    for (unsigned word = 0; word < 8; ++word) {
        if (present_end + 4 > rt_length) return false;
        const auto bits = le32(bytes + present_end);
        if (word == 0) first = bits;
        present_end += 4;
        if (!(bits & 0x80000000u)) break;
        if (word == 7) return false;
    }
    bool has_fcs{};
    std::size_t cursor = present_end;
    constexpr std::size_t sizes[] = {8, 1, 1, 4, 2, 1};
    constexpr std::size_t aligns[] = {8, 1, 1, 2, 2, 1};
    for (unsigned bit = 0; bit <= 5; ++bit) {
        if (!(first & (1u << bit))) continue;
        cursor = align(cursor, aligns[bit]);
        if (cursor + sizes[bit] > rt_length) return false;
        if (bit == 1) has_fcs = (bytes[cursor] & 0x10) != 0;
        if (bit == 5) {
            frame.rssi = static_cast<int8_t>(bytes[cursor]);
            frame.has_rssi = true;
        }
        cursor += sizes[bit];
    }
    if (has_fcs && length - rt_length < 4) return false;
    const auto* dot11 = bytes + rt_length;
    const auto frame_length = length - rt_length - (has_fcs ? 4 : 0);
    if (frame_length < 39 || dot11[0] != 0xd0 || (dot11[1] & 0x03) != 0) return false;
    frame.protected_frame = (dot11[1] & 0x40) != 0;
    if (frame.protected_frame && frame_length >= 32) {
        const auto* ccmp = dot11 + 24;
        frame.packet_number = uint64_t(ccmp[0]) | (uint64_t(ccmp[1]) << 8);
        for (unsigned i = 2; i < 6; ++i)
            frame.packet_number |= uint64_t(ccmp[i + 2]) << (8 * i);
    }
    std::copy_n(dot11 + 4, 6, frame.destination.begin());
    std::copy_n(dot11 + 10, 6, frame.source.begin());
    std::vector<uint8_t> decrypted;
    if (frame.protected_frame &&
        (!lmk || !decrypt_secure_action(dot11, frame_length, *lmk, decrypted))) return false;
    const auto* body = frame.protected_frame ? decrypted.data() : dot11 + 24;
    const auto body_length = frame.protected_frame ? decrypted.size() : frame_length - 24;
    if (body_length < 15 || body[0] != 0x7f ||
        std::memcmp(body + 1, Oui, 3) != 0 || body[8] != 0xdd ||
        body[9] < 5 || body_length < 10u + body[9] ||
        std::memcmp(body + 10, Oui, 3) != 0 || body[13] != 4 ||
        ((body[14] & 0x0f) != 1 &&
         ((body[14] & 0x0f) != 2 || (body[14] & 0x10)))) return false;
    frame.payload.assign(body + 15, body + 10 + body[9]);
    return true;
}

std::vector<uint8_t> make_air_frame(const Mac& source, const Mac& destination,
                                    const uint8_t* payload, std::size_t length,
                                    uint16_t sequence, uint32_t random_value) {
    if ((!payload && length) || length > 250) return {};
    std::vector<uint8_t> out(12 + 24 + 15 + length, 0);
    out[2] = 12;
    out[4] = 0x04; out[5] = 0x80; // Radiotap: rate and TX flags.
    out[8] = 2; // 1 Mbps, matching the Pager's ESP-NOW transport.
    out[10] = 0x08; // TX_NOACK: do not let monitor injection wait for MAC ACK.
    auto* dot11 = out.data() + 12;
    dot11[0] = 0xd0;
    std::copy(destination.begin(), destination.end(), dot11 + 4);
    std::copy(source.begin(), source.end(), dot11 + 10);
    std::copy(Broadcast.begin(), Broadcast.end(), dot11 + 16);
    put16(dot11 + 22, uint16_t((sequence & 0x0fff) << 4));
    auto* body = dot11 + 24;
    body[0] = 0x7f;
    std::copy_n(Oui, 3, body + 1);
    put32(body + 4, random_value);
    body[8] = 0xdd;
    body[9] = uint8_t(length + 5);
    std::copy_n(Oui, 3, body + 10);
    body[13] = 4; body[14] = 1;
    if (length) std::copy_n(payload, length, body + 15);
    return out;
}

bool parse_legacy(const uint8_t* bytes, std::size_t length, LegacyMessage& message) {
    message = {};
    if (!bytes || length != 212 || std::memcmp(bytes, "ENOW", 4) != 0 ||
        bytes[4] < 1 || bytes[4] > 6) return false;
    const auto size = le16(bytes + 9);
    if (size > 200) return false;
    message.type = static_cast<LegacyType>(bytes[4]);
    message.counter = le32(bytes + 5);
    message.text.assign(reinterpret_cast<const char*>(bytes + 11), size);
    return true;
}

std::array<uint8_t, 212> make_legacy(LegacyType type, uint32_t counter,
                                     const std::string& text) {
    std::array<uint8_t, 212> out{};
    if (text.size() > 200) return out;
    std::memcpy(out.data(), "ENOW", 4);
    out[4] = static_cast<uint8_t>(type);
    put32(out.data() + 5, counter);
    put16(out.data() + 9, static_cast<uint16_t>(text.size()));
    std::copy(text.begin(), text.end(), out.begin() + 11);
    return out;
}

bool parse_observation(const uint8_t* bytes, std::size_t length, Observation& observation) {
    observation = {};
    if (!Delivery::validObservation(bytes, length)) return false;
    std::size_t starts[6]{}, sizes[6]{};
    if (!Delivery::splitObservation(bytes, length, starts, sizes)) return false;
    const auto field = [&](unsigned i) {
        return std::string(reinterpret_cast<const char*>(bytes + starts[i]), sizes[i]);
    };
    if (!parse_mac(field(0), observation.address)) return false;
    observation.name = field(1);
    observation.security = field(2);
    if (!Delivery::decimal(bytes + starts[3], sizes[3], observation.channel) ||
        !Delivery::decimal(bytes + starts[4], sizes[4], observation.rssi)) return false;
    const auto type = field(5);
    observation.kind = type == "B" ? Kind::Ble : type == "W6" ? Kind::Wifi6 : Kind::Wifi;
    return true;
}

int frequency_mhz(Kind kind, int channel) {
    if (kind == Kind::Ble || channel <= 0) return 0;
    if (kind == Kind::Wifi6) return 5950 + 5 * channel;
    if (channel == 14) return 2484;
    return channel <= 13 ? 2407 + 5 * channel : 5000 + 5 * channel;
}

const std::array<uint8_t, 40>& scan_channels() {
    static constexpr std::array<uint8_t, 40> channels{{
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
        36, 40, 44, 48, 52, 56, 60, 64,
        100, 112, 116, 120, 124, 128, 132, 136, 140, 144,
        149, 153, 157, 161, 165, 169, 173, 177
    }};
    return channels;
}

} // namespace platform::cluster
