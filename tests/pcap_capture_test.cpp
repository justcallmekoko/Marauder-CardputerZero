// SPDX-License-Identifier: AGPL-3.0-only
#include "pcap_capture.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

int main() {
    using platform::pcap::HandshakeDecision;
    using platform::pcap::HandshakeArmDecision;
    assert(platform::pcap::handshake_decision(false, false, 119) == HandshakeDecision::Continue);
    assert(platform::pcap::handshake_decision(false, false, 120) == HandshakeDecision::Continue);
    assert(platform::pcap::handshake_decision(false, false, 3600) == HandshakeDecision::Continue);
    assert(platform::pcap::handshake_decision(false, true, 120) == HandshakeDecision::Complete);
    assert(platform::pcap::handshake_decision(true, true, 120) == HandshakeDecision::Error);
    assert(platform::pcap::handshake_arm_decision(false, false, 1439, 1440, 119) == HandshakeArmDecision::Continue);
    assert(platform::pcap::handshake_arm_decision(false, false, 1440, 1440, 119) == HandshakeArmDecision::Pause);
    assert(platform::pcap::handshake_arm_decision(false, false, 0, 1440, 120) == HandshakeArmDecision::Pause);
    assert(platform::pcap::handshake_arm_decision(false, true, 1440, 1440, 120) == HandshakeArmDecision::Complete);
    assert(platform::pcap::handshake_arm_decision(true, true, 1440, 1440, 120) == HandshakeArmDecision::Error);
    assert(platform::pcap::handshake_arm_deadline_safe(116499, 120, 3500));
    assert(!platform::pcap::handshake_arm_deadline_safe(116500, 120, 3500));
    assert(!platform::pcap::handshake_arm_deadline_safe(119999, 120, 3500));
    const auto path = std::filesystem::temp_directory_path() / "marauder-pcap-writer-test.pcap";
    const std::array<uint8_t, 4> frame{{0, 0, 4, 0}};
    platform::pcap::Writer writer;
    if (!writer.open(path) || !writer.append(frame.data(), frame.size(), 123456789) || !writer.flush()) return 1;
    writer.close();
    std::ifstream file(path, std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    file.close();
    std::filesystem::remove(path);
    if (bytes.size() != 44 || bytes[0] != 0xd4 || bytes[1] != 0xc3 || bytes[2] != 0xb2 || bytes[3] != 0xa1 ||
        bytes[4] != 2 || bytes[6] != 4 || bytes[20] != 127 || bytes[24] != 123 ||
        bytes[28] != 0x55 || bytes[29] != 0xf8 || bytes[30] != 0x06 || bytes[31] != 0 ||
        bytes[32] != 4 || bytes[36] != 4 || bytes[40] != 0 || bytes[43] != 0) {
        std::cerr << "PCAP header or packet record invalid\n";
        return 2;
    }
    std::vector<uint8_t> beacon{0, 0, 13, 0, 0x28, 0, 0, 0, 0x6c, 0x09, 0, 0, 0xd0};
    beacon.resize(13 + 24);
    beacon[13] = 0x80;
    const uint8_t ap[6]{0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    const uint8_t station[6]{0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
    for (int i = 0; i < 6; ++i) {
        beacon[13 + 4 + i] = 0xff;
        beacon[13 + 10 + i] = ap[i];
        beacon[13 + 16 + i] = ap[i];
    }
    const platform::pcap::Filter ap_filter{platform::pcap::Scope::AccessPoint, "10:20:30:40:50:60", 2412};
    const platform::pcap::Filter station_filter{platform::pcap::Scope::Station, "22:33:44:55:66:77", 2412};
    if (!platform::pcap::matches_packet(beacon.data(), beacon.size(), ap_filter) ||
        platform::pcap::matches_packet(beacon.data(), beacon.size(), station_filter) ||
        platform::pcap::matches_packet(beacon.data(), 4, ap_filter)) return 3;
    beacon[13] = 0x08;
    beacon[14] = 0x01;
    for (int i = 0; i < 6; ++i) {
        beacon[13 + 4 + i] = ap[i];
        beacon[13 + 10 + i] = station[i];
    }
    if (!platform::pcap::matches_packet(beacon.data(), beacon.size(), ap_filter) ||
        !platform::pcap::matches_packet(beacon.data(), beacon.size(), station_filter) ||
        platform::pcap::matches_packet(beacon.data(), beacon.size(),
                                      {platform::pcap::Scope::AccessPoint, "AA:BB:CC:DD:EE:FF", 2412}) ||
        platform::pcap::matches_packet(beacon.data(), beacon.size(),
                                      {platform::pcap::Scope::AccessPoint, "10:20:30:40:50:60", 2437}) ||
        !platform::pcap::matches_packet(beacon.data(), 4, {})) return 4;
    const platform::pcap::Filter handshake_filter{platform::pcap::Scope::Handshake,
        "10:20:30:40:50:60", 2412, "22:33:44:55:66:77"};
    std::vector<uint8_t> target_beacon{0, 0, 13, 0, 0x28, 0, 0, 0, 0x6c, 0x09, 0, 0, 0xd0};
    target_beacon.resize(13 + 36, 0);
    target_beacon[13] = 0x80;
    for (int i = 0; i < 6; ++i) {
        target_beacon[13 + 4 + i] = 0xff;
        target_beacon[13 + 10 + i] = ap[i];
        target_beacon[13 + 16 + i] = ap[i];
    }
    if (platform::pcap::inspect_handshake_packet(target_beacon.data(), target_beacon.size(),
                                                 handshake_filter).kind !=
        platform::pcap::HandshakePacket::Beacon) return 5;
    for (const auto mutation : {0, 1, 2, 3, 4}) {
        auto invalid = target_beacon;
        if (mutation == 0) invalid[14] |= 0x40;             // Protected.
        if (mutation == 1) invalid[14] |= 0x01;             // To DS.
        if (mutation == 2) invalid[14] |= 0x04;             // More fragments.
        if (mutation == 3) invalid[13 + 4] = 0x00;          // Addr1 not broadcast.
        if (mutation == 4) invalid[13 + 10] ^= 0x01;        // Addr2 != Addr3/AP.
        if (platform::pcap::matches_packet(invalid.data(), invalid.size(), handshake_filter)) return 6;
    }
    auto foreign_beacon = target_beacon;
    foreign_beacon[13 + 16] = 0x42;
    if (platform::pcap::matches_packet(foreign_beacon.data(), foreign_beacon.size(), handshake_filter)) return 6;

    auto key_frame = [&](unsigned info, bool from_ap, unsigned replay) {
        std::vector<uint8_t> frame{0, 0, 13, 0, 0x28, 0, 0, 0, 0x6c, 0x09, 0, 0, 0xd0};
        frame.resize(13 + 24, 0);
        frame[13] = 0x08;
        frame[14] = from_ap ? 0x02 : 0x01;
        for (int i = 0; i < 6; ++i) {
            frame[13 + 4 + i] = from_ap ? station[i] : ap[i];
            frame[13 + 10 + i] = from_ap ? ap[i] : station[i];
            frame[13 + 16 + i] = ap[i];
        }
        frame.insert(frame.end(), {0xAA, 0xAA, 0x03, 0, 0, 0, 0x88, 0x8E});
        frame.resize(13 + 24 + 8 + 99, 0);
        const auto key = 13 + 24 + 8;
        frame[key] = 2;
        frame[key + 1] = 3;
        frame[key + 3] = 95;
        frame[key + 4] = 2;
        frame[key + 5] = static_cast<uint8_t>(info >> 8);
        frame[key + 6] = static_cast<uint8_t>(info);
        frame[key + 16] = static_cast<uint8_t>(replay);
        for (int i = 0; i < 32; ++i) frame[key + 17 + i] = static_cast<uint8_t>(i + 1);
        return frame;
    };
    platform::pcap::HandshakeCoherence coherent;
    unsigned seen{};
    for (const auto message : {1u, 2u, 3u, 4u}) {
        const auto frame = key_frame(message == 1 ? 0x008A : message == 2 ? 0x010A :
                                     message == 3 ? 0x03CA : 0x030A,
                                     message == 1 || message == 3, message <= 2 ? 5 : 6);
        const auto observation = platform::pcap::inspect_handshake_packet(
            frame.data(), frame.size(), handshake_filter);
        if (observation.kind != platform::pcap::HandshakePacket::Eapol ||
            observation.evidence.message != message) return 7;
        seen |= 1u << (message - 1);
        coherent.observe(observation);
    }
    if (seen != 0x0f || !coherent.complete()) return 8;
    // WPA1/TKIP message 4 has no Secure bit; its empty Key Data separates it
    // from message 2. WPA2 without Secure must still be rejected as message 4.
    auto wpa1_m4 = key_frame(0x0109, false, 6);
    wpa1_m4[13 + 24 + 8 + 4] = 254;
    const auto wpa1_observation = platform::pcap::inspect_handshake_packet(
        wpa1_m4.data(), wpa1_m4.size(), handshake_filter);
    if (wpa1_observation.kind != platform::pcap::HandshakePacket::Eapol ||
        wpa1_observation.evidence.message != 4) return 8;
    const auto valid_m2 = key_frame(0x010A, false, 5);
    const auto with_radiotap_flags = [](const std::vector<uint8_t>& original, uint8_t flags,
                                         bool append_fcs) {
        std::vector<uint8_t> framed{0, 0, 15, 0, 0x2a, 0, 0, 0, flags, 0,
                                    0x6c, 0x09, 0, 0, 0xd0};
        framed.insert(framed.end(), original.begin() + 13, original.end());
        if (append_fcs) framed.insert(framed.end(), {0xde, 0xad, 0xbe, 0xef});
        return framed;
    };
    const auto trailing_fcs = with_radiotap_flags(valid_m2, 0x10, true);
    if (platform::pcap::inspect_handshake_packet(trailing_fcs.data(), trailing_fcs.size(),
                                                  handshake_filter).kind !=
        platform::pcap::HandshakePacket::Eapol) return 16;
    const auto bad_fcs = with_radiotap_flags(valid_m2, 0x40, false);
    if (platform::pcap::inspect_handshake_packet(bad_fcs.data(), bad_fcs.size(),
                                                  handshake_filter).kind !=
        platform::pcap::HandshakePacket::Ignore) return 16;
    const auto bad_trailing_fcs = with_radiotap_flags(valid_m2, 0x50, true);
    if (platform::pcap::matches_packet(bad_trailing_fcs.data(), bad_trailing_fcs.size(),
                                       handshake_filter)) return 16;

    auto qos_m2 = valid_m2;
    qos_m2[13] = 0x88;
    qos_m2.insert(qos_m2.begin() + 13 + 24, {0x00, 0x00});
    auto qos_observation = platform::pcap::inspect_handshake_packet(
        qos_m2.data(), qos_m2.size(), handshake_filter);
    if (qos_observation.kind != platform::pcap::HandshakePacket::Eapol ||
        qos_observation.evidence.message != 2) return 16;
    auto qos_ht_m2 = valid_m2;
    qos_ht_m2[13] = 0x88;
    qos_ht_m2[14] |= 0x80;
    qos_ht_m2.insert(qos_ht_m2.begin() + 13 + 24, {0x00, 0x00, 0x11, 0x22, 0x33, 0x44});
    qos_observation = platform::pcap::inspect_handshake_packet(
        qos_ht_m2.data(), qos_ht_m2.size(), handshake_filter);
    if (qos_observation.kind != platform::pcap::HandshakePacket::Eapol ||
        qos_observation.evidence.message != 2) return 16;
    auto amsdu = qos_m2;
    amsdu[13 + 24] = 0x80;
    if (platform::pcap::matches_packet(amsdu.data(), amsdu.size(), handshake_filter)) return 16;
    auto short_qos = valid_m2;
    short_qos[13] = 0x88;
    short_qos.resize(13 + 25);
    if (platform::pcap::matches_packet(short_qos.data(), short_qos.size(), handshake_filter)) return 16;
    auto short_ht = qos_m2;
    short_ht[14] |= 0x80;
    short_ht.resize(13 + 29);
    if (platform::pcap::matches_packet(short_ht.data(), short_ht.size(), handshake_filter)) return 16;

    auto pmkid = key_frame(0x008A, true, 7);
    const auto pmkid_key = 13 + 24 + 8;
    pmkid.insert(pmkid.end(), {0xdd, 20, 0x00, 0x0f, 0xac, 4,
                               1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16});
    pmkid[pmkid_key + 2] = 0;
    pmkid[pmkid_key + 3] = 117;
    pmkid[pmkid_key + 97] = 0;
    pmkid[pmkid_key + 98] = 22;
    const auto pmkid_observation = platform::pcap::inspect_handshake_packet(
        pmkid.data(), pmkid.size(), handshake_filter);
    if (pmkid_observation.kind != platform::pcap::HandshakePacket::Eapol ||
        pmkid_observation.evidence.message != 1 || !pmkid_observation.pmkid) return 17;
    for (const auto oversized : {21u, 255u}) {
        auto invalid = pmkid;
        invalid[pmkid_key + 100] = static_cast<uint8_t>(oversized);
        invalid.insert(invalid.end(), oversized - 20, 0x42);
        const auto key_data = oversized + 2;
        const auto declared = 95 + key_data;
        invalid[pmkid_key + 2] = static_cast<uint8_t>(declared >> 8);
        invalid[pmkid_key + 3] = static_cast<uint8_t>(declared);
        invalid[pmkid_key + 97] = static_cast<uint8_t>(key_data >> 8);
        invalid[pmkid_key + 98] = static_cast<uint8_t>(key_data);
        if (platform::pcap::matches_packet(invalid.data(), invalid.size(), handshake_filter)) return 18;
    }
    for (const auto mutation : {0, 1, 2, 3, 4}) {
        auto invalid = pmkid;
        if (mutation == 0) invalid[pmkid_key + 101] = 0x01; // Wrong OUI: valid vendor IE, not PMKID.
        if (mutation == 1) invalid[pmkid_key + 104] = 3;    // Wrong KDE type: not PMKID.
        if (mutation == 2) invalid[pmkid_key + 100] = 19;   // KDE too short and trailing byte.
        if (mutation == 3) invalid[pmkid_key + 100] = 30;   // KDE overruns key data.
        if (mutation == 4) {
            invalid.resize(pmkid_key + 99 + 5);
            invalid[pmkid_key + 2] = 0; invalid[pmkid_key + 3] = 100;
            invalid[pmkid_key + 97] = 0; invalid[pmkid_key + 98] = 5;
            invalid[pmkid_key + 100] = 3; // RSN OUI without a KDE data type.
        }
        const auto observed = platform::pcap::inspect_handshake_packet(
            invalid.data(), invalid.size(), handshake_filter);
        if (mutation < 2) {
            if (observed.kind != platform::pcap::HandshakePacket::Eapol || observed.pmkid) return 18;
        } else if (observed.kind != platform::pcap::HandshakePacket::Ignore) return 18;
    }
    auto wrong_frequency = valid_m2;
    wrong_frequency[8] = 0x85; wrong_frequency[9] = 0x09;
    if (platform::pcap::matches_packet(wrong_frequency.data(), wrong_frequency.size(), handshake_filter)) return 19;
    auto wrong_ap = valid_m2;
    wrong_ap[13 + 4] ^= 0x01;
    if (platform::pcap::matches_packet(wrong_ap.data(), wrong_ap.size(), handshake_filter)) return 19;
    for (const auto mutation : {0,1,2,3,4,5,6,7,8,9,10,11}) {
        auto invalid = valid_m2;
        const auto key_offset = 13 + 24 + 8;
        if (mutation == 0) invalid[14] |= 0x40;             // Protected.
        if (mutation == 1) invalid[14] = 0x03;              // WDS.
        if (mutation == 2) invalid[14] |= 0x04;             // More fragments.
        if (mutation == 3) invalid[13] = 0x88;              // Unsupported QoS.
        if (mutation == 4) invalid[13 + 24] = 0xab;         // Bad LLC SNAP.
        if (mutation == 5) invalid[key_offset] = 0;         // Unsupported EAPOL version.
        if (mutation == 6) invalid[key_offset + 1] = 0;     // Not EAPOL-Key.
        if (mutation == 7) invalid[key_offset + 3] = 94;    // Declared length mismatch.
        if (mutation == 8) invalid[key_offset + 4] = 1;     // Unsupported descriptor.
        if (mutation == 9) invalid[key_offset + 6] &= ~7;   // Invalid descriptor version.
        if (mutation == 10) invalid[key_offset + 6] &= ~8;  // Not Pairwise.
        if (mutation == 11) invalid[key_offset + 6] = (invalid[key_offset + 6] & ~7u) | 4u; // Unsupported descriptor version.
        if (platform::pcap::matches_packet(invalid.data(), invalid.size(), handshake_filter)) return 9;
    }
    for (const auto forbidden : {0x0010u, 0x0400u, 0x0800u, 0x2000u, 0x4000u, 0x8000u}) {
        auto invalid = valid_m2;
        const auto key_offset = 13 + 24 + 8;
        const auto info = static_cast<unsigned>((invalid[key_offset + 5] << 8) | invalid[key_offset + 6]) | forbidden;
        invalid[key_offset + 5] = static_cast<uint8_t>(info >> 8);
        invalid[key_offset + 6] = static_cast<uint8_t>(info);
        if (platform::pcap::matches_packet(invalid.data(), invalid.size(), handshake_filter)) return 9;
    }
    auto zero_snonce = valid_m2;
    std::fill_n(zero_snonce.begin() + (13 + 24 + 8 + 17), 32, 0);
    if (platform::pcap::matches_packet(zero_snonce.data(), zero_snonce.size(), handshake_filter)) return 9;
    auto malformed_key_data = key_frame(0x010A, false, 5);
    const auto malformed_key = 13 + 24 + 8;
    malformed_key_data[malformed_key + 97] = 0;
    malformed_key_data[malformed_key + 98] = 8;
    if (platform::pcap::matches_packet(malformed_key_data.data(), malformed_key_data.size(),
                                       handshake_filter)) return 9;
    auto malformed_tlv = key_frame(0x03CA, true, 6);
    malformed_tlv.resize(malformed_tlv.size() + 4, 0);
    malformed_tlv[malformed_key + 3] = 99;
    malformed_tlv[malformed_key + 98] = 4;
    malformed_tlv[malformed_key + 99] = 221;
    malformed_tlv[malformed_key + 100] = 10;
    if (platform::pcap::matches_packet(malformed_tlv.data(), malformed_tlv.size(),
                                       handshake_filter)) return 10;
    auto wrong_station = key_frame(0x010A, false, 5);
    wrong_station[13 + 10] = 0x44;
    const auto other_station = platform::pcap::inspect_handshake_packet(
        wrong_station.data(), wrong_station.size(), handshake_filter);
    if (other_station.kind != platform::pcap::HandshakePacket::Eapol ||
        other_station.station != "44:33:44:55:66:77" ||
        platform::pcap::matches_packet(wrong_station.data(), 12, handshake_filter)) return 11;
    auto wrong_replay = key_frame(0x030A, false, 9);
    const auto fourth = platform::pcap::inspect_handshake_packet(wrong_replay.data(), wrong_replay.size(), handshake_filter);
    platform::pcap::HandshakeCoherence incomplete;
    incomplete.observe(fourth);
    if (incomplete.complete()) return 12;
    platform::pcap::HandshakeCoherence unordered;
    for (const auto message : {4u, 3u, 2u, 1u}) {
        const auto frame = key_frame(message == 1 ? 0x008A : message == 2 ? 0x010A :
                                     message == 3 ? 0x03CA : 0x030A,
                                     message == 1 || message == 3, message <= 2 ? 5 : 6);
        unordered.observe(platform::pcap::inspect_handshake_packet(frame.data(), frame.size(), handshake_filter));
    }
    if (unordered.complete()) return 13;
    platform::pcap::HandshakeCoherence retried;
    for (const auto message : {1u, 2u, 1u, 3u, 4u}) {
        const auto frame = key_frame(message == 1 ? 0x008A : message == 2 ? 0x010A :
                                     message == 3 ? 0x03CA : 0x030A,
                                     message == 1 || message == 3, message <= 2 ? 5 : 6);
        retried.observe(platform::pcap::inspect_handshake_packet(frame.data(), frame.size(), handshake_filter));
    }
    if (!retried.complete()) return 14;
    platform::pcap::HandshakeCoherence overflow;
    platform::pcap::HandshakeObservation evidence;
    evidence.kind = platform::pcap::HandshakePacket::Eapol;
    evidence.evidence.message = 1; evidence.evidence.replay = UINT64_MAX; evidence.evidence.nonce.fill(1);
    overflow.observe(evidence);
    evidence.client_transmitted = true; evidence.evidence.message = 2; overflow.observe(evidence);
    evidence.client_transmitted = false; evidence.evidence.message = 3; evidence.evidence.replay = 0; overflow.observe(evidence);
    evidence.client_transmitted = true; evidence.evidence.message = 4; overflow.observe(evidence);
    if (overflow.complete()) return 15;
    return 0;
}
