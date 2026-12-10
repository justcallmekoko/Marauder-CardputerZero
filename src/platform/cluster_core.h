// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cluster_protocol.h"
#include "cluster_receipts.h"
#include "c5_protocol/ClusterControl.h"
#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace platform::cluster {

struct Outbound {
    Mac destination{};
    std::vector<uint8_t> payload;
    bool encrypted{};
};

struct PendingRecord {
    Observation observation;
    std::string text;
    uint64_t ticket{};
};

struct NodeView {
    Mac mac{};
    bool active{}, external_6g{}, control{}, applied{}, ble{}, ble_assigned{};
    uint8_t first{}, last{}, index{}, count{};
    uint32_t age_ms{}, observations{};
    int rssi{-128};
};

// Confined to one radio worker. The UI hands back durable-log outcomes using
// ticket IDs; the Core never acknowledges a v2 record as persisted before then.
class Core {
public:
    Core(Mac mac, uint64_t session, bool encryption = false);
    void receive(const AirFrame& frame, uint32_t now_ms,
                 bool fast_legacy_ack = false);
    void service(uint32_t now_ms);
    bool take_outbound(Outbound& frame);
    bool take_record(PendingRecord& record);
    void complete(uint64_t ticket, Delivery::Status status);
    void restore_receipts(const std::vector<DurableReceipt>& receipts);
    std::vector<NodeView> nodes(uint32_t now_ms) const;
    std::size_t active_nodes() const;
    const Mac& mac() const { return mac_; }

private:
    struct Node {
        Mac mac{};
        bool used{}, active{}, external_6g{}, applied{}, control{}, ble_capable{}, secure{};
        uint64_t rx_pn{};
        uint32_t last_seen{}, last_assignment{}, observations{};
        int rssi{-128};
        uint8_t first{}, last{}, index{}, count{};
        ClusterControl::Capability capability{};
        ClusterControl::Retry retry;
    };
    struct Receipt { Mac source{}; Delivery::RecordId id{}; Delivery::Status status{}; };
    Mac mac_{};
    uint64_t session_{};
    bool encryption_{};
    uint8_t topology_version_{};
    uint32_t control_generation_{};
    Mac ble_owner_{};
    uint64_t next_ticket_{1};
    std::array<Node, MaxNodes> nodes_{};
    std::deque<Outbound> outbound_;
    std::deque<PendingRecord> records_;
    std::deque<Receipt> receipts_;
    std::unordered_map<uint64_t, Receipt> awaiting_;
    struct LegacyReceipt { Mac source{}; uint32_t counter{}; std::string type; int frequency{}; };
    std::unordered_map<uint64_t, LegacyReceipt> awaiting_legacy_;

    Node* find(const Mac& mac);
    Node* touch(const Mac& mac, uint32_t now, int rssi, bool join, bool external);
    void topology_changed();
    void assign(Node& node, uint32_t now);
    void send(const Mac& destination, const uint8_t* data, std::size_t length,
              bool force_plaintext = false);
    void send_legacy(const Mac& destination, LegacyType type, uint32_t counter,
                     const std::string& text = {}, bool force_plaintext = false);
    void acknowledge(const Mac& destination, Delivery::RecordId id, Delivery::Status status);
};

} // namespace platform::cluster
