#include "../src/platform/cluster_protocol.h"
#include <cassert>
#include <cstring>

int main() {
    using namespace platform::cluster;
    Mac core{}, pager{};
    assert(parse_mac("FC:22:1C:30:69:5A", core));
    assert(parse_mac("00:13:37:AE:7D:D8", pager));
    assert(!parse_mac("00:13:37:AE:7D:XX", pager));
    assert(mac_string(core) == "FC:22:1C:30:69:5A");

    // The Pager's wire struct is <4sBIH201s> and has a 212-byte payload.
    const auto request = make_legacy(LegacyType::CoreRequest, 3, "C5P1;ROLE=EXTERNAL;BANDS=6");
    assert(request.size() == 212);
    assert(std::memcmp(request.data(), "ENOW", 4) == 0);
    assert(request[4] == 1 && request[5] == 3 && request[9] == 26);
    LegacyMessage parsed;
    assert(parse_legacy(request.data(), request.size(), parsed));
    assert(parsed.type == LegacyType::CoreRequest && parsed.counter == 3);
    assert(parsed.text == "C5P1;ROLE=EXTERNAL;BANDS=6");
    assert(!parse_legacy(request.data(), request.size() - 1, parsed));

    const auto air = make_air_frame(pager, Broadcast, request.data(), request.size(), 7, 0x12345678);
    assert(air.size() == 12 + 24 + 15 + request.size());
    assert(air[2] == 12 && air[10] == 0x08 && air[12] == 0xd0 && air[36] == 0x7f);
    AirFrame decoded;
    assert(parse_air_frame(air.data(), air.size(), decoded));
    assert(decoded.source == pager && decoded.destination == Broadcast);
    assert(decoded.payload.size() == request.size());
    assert(std::memcmp(decoded.payload.data(), request.data(), request.size()) == 0);
    auto v2 = air;
    v2[12 + 24 + 14] = 2; // ESP-NOW v2 single vendor element.
    assert(parse_air_frame(v2.data(), v2.size(), decoded));
    assert(decoded.source == pager && decoded.payload.size() == request.size());
    v2[12 + 24 + 14] = 0x12; // Fragmented v2 data needs reassembly; reject it.
    assert(!parse_air_frame(v2.data(), v2.size(), decoded));
    v2[12 + 24 + 14] = 3;
    assert(!parse_air_frame(v2.data(), v2.size(), decoded));
    auto invalid = air;
    invalid[36] = 0x00;
    assert(!parse_air_frame(invalid.data(), invalid.size(), decoded));

    const auto record = make_legacy(LegacyType::Text, 42,
        "AA:BB:CC:DD:EE:FF,Test AP,[WPA2-PSK-CCMP][ESS],5,-57,W6");
    assert(parse_legacy(record.data(), record.size(), parsed));
    assert(parsed.counter == 42 && parsed.type == LegacyType::Text);
    const auto ack = make_legacy(LegacyType::RecordAck, 42, "W6,5975");
    assert(parse_legacy(ack.data(), ack.size(), parsed));
    assert(parsed.text == "W6,5975");
    assert(frequency_mhz(Kind::Wifi6, 5) == 5975);
    assert(scan_channels().front() == 1 && scan_channels().back() == 177);
}
