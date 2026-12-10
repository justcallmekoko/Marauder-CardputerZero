#include "../src/platform/cluster_core.h"
#include <cassert>
#include <cstring>

using namespace platform::cluster;

static AirFrame inbound(const Mac& source, const Mac& destination,
                        const uint8_t* data, std::size_t size, int rssi = -53) {
    AirFrame frame;
    frame.source = source;
    frame.destination = destination;
    frame.payload.assign(data, data + size);
    frame.rssi = rssi;
    frame.has_rssi = true;
    return frame;
}

int main() {
    Mac core_mac{}, pager{}, node_mac{};
    assert(parse_mac("FC:22:1C:30:69:5A", core_mac));
    assert(parse_mac("00:13:37:AE:7D:D8", pager));
    assert(parse_mac("A0:B1:C2:D3:E4:F5", node_mac));
    Core core(core_mac, 0x0123456789abcdefULL);
    Outbound output;
    PendingRecord record;

    const auto request = make_legacy(LegacyType::CoreRequest, 0,
                                     "C5P1;ROLE=EXTERNAL;BANDS=6");
    core.receive(inbound(pager, Broadcast, request.data(), request.size()), 100);
    assert(core.active_nodes() == 0); // A request does not prove the Pager heard us.
    assert(core.take_outbound(output) && output.destination == pager);
    LegacyMessage reply;
    assert(parse_legacy(output.payload.data(), output.payload.size(), reply));
    assert(reply.type == LegacyType::CoreReply && reply.text == "DELIVERY=2");
    assert(!core.take_outbound(output)); // External 6 GHz nodes have no C5 channel assignment.
    const auto pager_heartbeat = make_legacy(LegacyType::Heartbeat, 1,
                                            "C5P1;ROLE=EXTERNAL;BANDS=6");
    core.receive(inbound(pager, core_mac, pager_heartbeat.data(), pager_heartbeat.size()), 101);
    assert(core.active_nodes() == 1);
    const auto pager_nodes = core.nodes(102);
    assert(pager_nodes.size() == 1 && pager_nodes[0].external_6g && pager_nodes[0].rssi == -53);

    const auto text = make_legacy(LegacyType::Text, 81,
        "AA:BB:CC:DD:EE:FF,Drone AP,[WPA2-PSK-CCMP][ESS],5,-60,W6");
    core.receive(inbound(pager, core_mac, text.data(), text.size()), 105);
    assert(core.take_record(record));
    assert(record.observation.kind == Kind::Wifi6 && record.observation.channel == 5);
    core.complete(record.ticket, Delivery::Status::Persisted);
    assert(core.take_outbound(output));
    assert(parse_legacy(output.payload.data(), output.payload.size(), reply));
    assert(reply.type == LegacyType::RecordAck && reply.counter == 81 &&
           reply.text == "W6,5975");

    const auto fast_text = make_legacy(LegacyType::Text, 82,
        "AA:BB:CC:DD:EE:FE,Nearby AP,[OPEN],5,-61,W6");
    core.receive(inbound(pager, core_mac, fast_text.data(), fast_text.size()), 106, true);
    assert(core.take_outbound(output));
    assert(parse_legacy(output.payload.data(), output.payload.size(), reply));
    assert(reply.type == LegacyType::RecordAck && reply.counter == 82 &&
           reply.text == "W6,5975");
    assert(core.take_record(record));
    core.complete(record.ticket, Delivery::Status::RejectedGps);
    assert(!core.take_outbound(output)); // A later storage outcome cannot double ACK.

    ClusterControl::Capability capability{0x8877665544332211ULL, 123, true};
    uint8_t capability_wire[ClusterControl::CapabilitySize]{};
    assert(ClusterControl::encodeCapability(capability, capability_wire, sizeof(capability_wire)));
    const auto modern_request = make_legacy(LegacyType::CoreRequest, 0,
        std::string(reinterpret_cast<const char*>(capability_wire), sizeof(capability_wire)));
    core.receive(inbound(node_mac, Broadcast, modern_request.data(), modern_request.size()), 200);
    assert(core.active_nodes() == 1); // C5 requests are provisional until a heartbeat.
    assert(core.take_outbound(output));
    assert(parse_legacy(output.payload.data(), output.payload.size(), reply));
    assert(reply.type == LegacyType::CoreReply);

    const auto heartbeat = make_legacy(LegacyType::Heartbeat, 1,
        std::string(reinterpret_cast<const char*>(capability_wire), sizeof(capability_wire)));
    core.receive(inbound(node_mac, core_mac, heartbeat.data(), heartbeat.size()), 300);
    assert(core.active_nodes() == 2);
    ClusterControl::Hello hello;
    ClusterControl::Message assignment;
    bool saw_hello = false, saw_assignment = false;
    while (core.take_outbound(output)) {
        if (ClusterControl::decodeHello(output.payload.data(), output.payload.size(), hello))
            saw_hello = true;
        if (ClusterControl::decode(output.payload.data(), output.payload.size(), assignment))
            saw_assignment = true;
    }
    assert(saw_hello && saw_assignment);
    assert(hello.coreSession == 0x0123456789abcdefULL && hello.nodeSession == capability.nodeSession);
    assert(assignment.range.first == 0 && assignment.range.last == 39 && assignment.ble);
    assignment.type = ClusterControl::Applied;
    uint8_t applied[ClusterControl::WireSize]{};
    assert(ClusterControl::encode(assignment, applied, sizeof(applied)));
    core.receive(inbound(node_mac, core_mac, applied, sizeof(applied)), 400);
    const auto status = core.nodes(401);
    assert(status.size() == 2 && status[1].control && status[1].applied &&
           status[1].ble_assigned);

    const std::string line = "12:34:56:78:9A:BC,Test,[WPA2-PSK-CCMP][ESS],6,-45,W";
    Delivery::Frame observation;
    observation.type = Delivery::Observation;
    observation.id = {0xdeadbeefULL, 7};
    observation.length = static_cast<uint16_t>(line.size());
    std::memcpy(observation.payload, line.data(), line.size());
    uint8_t wire[Delivery::MaxFrame]{};
    const auto wire_size = Delivery::encode(observation, wire, sizeof(wire));
    assert(wire_size);
    core.receive(inbound(node_mac, core_mac, wire, wire_size), 500);
    assert(core.take_record(record) && record.observation.reliable);
    core.complete(record.ticket, Delivery::Status::Persisted);
    assert(core.take_outbound(output));
    Delivery::Frame ack;
    assert(Delivery::decode(output.payload.data(), output.payload.size(), ack));
    assert(ack.type == Delivery::Ack && ack.status == Delivery::Status::Persisted);
    core.receive(inbound(node_mac, core_mac, wire, wire_size), 550);
    assert(!core.take_record(record));
    assert(core.take_outbound(output));
    assert(Delivery::decode(output.payload.data(), output.payload.size(), ack));
    assert(ack.status == Delivery::Status::DuplicatePersisted);

    observation.id.sequence = 8;
    const auto retry_size = Delivery::encode(observation, wire, sizeof(wire));
    core.receive(inbound(node_mac, core_mac, wire, retry_size), 600);
    assert(core.take_record(record));
    core.complete(record.ticket, Delivery::Status::RejectedGps);
    assert(core.take_outbound(output));
    assert(Delivery::decode(output.payload.data(), output.payload.size(), ack));
    assert(ack.status == Delivery::Status::RejectedGps);
    core.receive(inbound(node_mac, core_mac, wire, retry_size), 700);
    assert(core.take_record(record)); // GPS rejection cannot poison dedupe.
    core.complete(record.ticket, Delivery::Status::Persisted);
    assert(core.take_outbound(output));
    assert(Delivery::decode(output.payload.data(), output.payload.size(), ack));
    assert(ack.status == Delivery::Status::Persisted);

    Mac second_node{};
    assert(parse_mac("90:00:00:00:00:01", second_node));
    core.receive(inbound(second_node, Broadcast, modern_request.data(), modern_request.size()), 800);
    assert(core.take_outbound(output));
    assert(parse_legacy(output.payload.data(), output.payload.size(), reply));
    auto second_capability = capability;
    second_capability.nodeSession++;
    second_capability.request++;
    assert(ClusterControl::encodeCapability(second_capability, capability_wire,
                                            sizeof(capability_wire)));
    const auto second_heartbeat = make_legacy(LegacyType::Heartbeat, 1,
        std::string(reinterpret_cast<const char*>(capability_wire), sizeof(capability_wire)));
    core.receive(inbound(second_node, core_mac, second_heartbeat.data(), second_heartbeat.size()), 900);
    core.service(901);
    bool first_range = false, second_range = false;
    while (core.take_outbound(output)) {
        ClusterControl::Message plan;
        if (!ClusterControl::decode(output.payload.data(), output.payload.size(), plan) ||
            plan.type != ClusterControl::Assignment) continue;
        if (output.destination == node_mac)
            first_range = plan.range.first == 0 && plan.range.last == 19 && plan.ble;
        if (output.destination == second_node)
            second_range = plan.range.first == 20 && plan.range.last == 39 && !plan.ble;
    }
    assert(first_range && second_range);

    Core secure_core(core_mac, 0x1000, true);
    secure_core.receive(inbound(node_mac, Broadcast, modern_request.data(),
                                modern_request.size()), 1000);
    assert(secure_core.take_outbound(output) && !output.encrypted);
    assert(parse_legacy(output.payload.data(), output.payload.size(), reply) &&
           reply.type == LegacyType::CoreReply);
    secure_core.receive(inbound(node_mac, core_mac, heartbeat.data(), heartbeat.size()), 1001);
    assert(secure_core.active_nodes() == 0); // No plaintext downgrade after pairing.
    auto encrypted_heartbeat = inbound(node_mac, core_mac, heartbeat.data(), heartbeat.size());
    encrypted_heartbeat.protected_frame = true;
    encrypted_heartbeat.packet_number = 42;
    secure_core.receive(encrypted_heartbeat, 1002);
    assert(secure_core.active_nodes() == 1);
    bool saw_secure_assignment = false;
    while (secure_core.take_outbound(output)) {
        assert(output.encrypted);
        saw_secure_assignment = true;
    }
    assert(saw_secure_assignment);
    secure_core.receive(encrypted_heartbeat, 1003); // Replayed PN is ignored.
    assert(!secure_core.take_outbound(output));

    auto encrypted_record = inbound(node_mac, core_mac, wire, retry_size);
    encrypted_record.protected_frame = true;
    encrypted_record.packet_number = 43;
    secure_core.receive(encrypted_record, 1004);
    assert(secure_core.take_record(record));
    secure_core.complete(record.ticket, Delivery::Status::Persisted);
    assert(secure_core.take_outbound(output) && output.encrypted);

    core.service(21000);
    assert(core.active_nodes() == 1); // Pager uses the legacy 60 second liveness window.

    // A busy C5 can spend longer than one heartbeat interval scanning away
    // from channel 6. A valid observation proves it is still present.
    Core busy_core(core_mac, 0x3000);
    busy_core.receive(inbound(node_mac, Broadcast, modern_request.data(),
                              modern_request.size()), 100);
    busy_core.receive(inbound(node_mac, core_mac, heartbeat.data(), heartbeat.size()), 200);
    assert(busy_core.active_nodes() == 1);
    busy_core.receive(inbound(node_mac, core_mac, wire, retry_size), 19000);
    busy_core.service(20500);
    assert(busy_core.active_nodes() == 1);
    busy_core.service(40001);
    assert(busy_core.active_nodes() == 0);

    // Four C5 nodes must cover the entire shared 2.4/5 GHz scan table once.
    Core coverage_core(core_mac, 0x4000);
    for (uint8_t index = 0; index < 4; ++index) {
        Mac peer = node_mac;
        peer[5] = index;
        ClusterControl::Capability peer_capability{capability.nodeSession + index + 1,
                                                    capability.request + index + 1, true};
        uint8_t peer_wire[ClusterControl::CapabilitySize]{};
        assert(ClusterControl::encodeCapability(peer_capability, peer_wire, sizeof(peer_wire)));
        const auto peer_text = std::string(reinterpret_cast<const char*>(peer_wire), sizeof(peer_wire));
        const auto peer_request = make_legacy(LegacyType::CoreRequest, 0, peer_text);
        const auto peer_heartbeat = make_legacy(LegacyType::Heartbeat, 1, peer_text);
        coverage_core.receive(inbound(peer, Broadcast, peer_request.data(), peer_request.size()),
                              100 + index);
        coverage_core.receive(inbound(peer, core_mac, peer_heartbeat.data(), peer_heartbeat.size()),
                              200 + index);
    }
    const auto coverage_nodes = coverage_core.nodes(300);
    assert(coverage_nodes.size() == 4);
    std::array<unsigned, 40> coverage{};
    for (const auto& node : coverage_nodes) {
        assert(node.last >= node.first && node.last - node.first + 1 == 10);
        for (unsigned channel = node.first; channel <= node.last; ++channel) ++coverage[channel];
    }
    for (const auto count : coverage) assert(count == 1);
}
