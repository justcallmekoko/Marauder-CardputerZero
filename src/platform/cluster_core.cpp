// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_core.h"
#include <algorithm>
#include <cstring>

namespace platform::cluster {
namespace {
bool external_capability(const std::string& text) {
    return text == "C5P1;ROLE=EXTERNAL;BANDS=6";
}
}

Core::Core(Mac mac, uint64_t session, bool encryption)
    : mac_(mac), session_(session ? session : 1), encryption_(encryption) {}

void Core::restore_receipts(const std::vector<DurableReceipt>& receipts) {
    receipts_.clear();
    for (const auto& item : receipts) {
        if (receipts_.size() == ReceiptCapacity) receipts_.pop_front();
        receipts_.push_back({item.source, item.id, item.status});
    }
}

Core::Node* Core::find(const Mac& mac) {
    for (auto& node : nodes_) if (node.used && node.mac == mac) return &node;
    return nullptr;
}

Core::Node* Core::touch(const Mac& mac, uint32_t now, int rssi, bool join, bool external) {
    auto* node = find(mac);
    if (!node) {
        for (auto& candidate : nodes_) if (!candidate.used) {
            candidate = {};
            candidate.mac = mac;
            candidate.used = true;
            node = &candidate;
            break;
        }
    }
    if (!node) return nullptr;
    node->last_seen = now;
    node->rssi = rssi;
    if (external) node->external_6g = true;
    // Discovery alone proves reception at this Core, not that the node heard
    // our reply. A heartbeat is the first evidence of a two-way link.
    if (join && !node->active) {
        node->active = true;
        topology_changed();
    }
    return node;
}

void Core::topology_changed() {
    if (++topology_version_ == 0) ++topology_version_;
    std::vector<Node*> normal;
    for (auto& node : nodes_) if (node.used && node.active && !node.external_6g)
        normal.push_back(&node);
    for (std::size_t i = 0; i < normal.size(); ++i) {
        auto& node = *normal[i];
        node.index = static_cast<uint8_t>(i);
        node.count = static_cast<uint8_t>(normal.size());
        node.first = static_cast<uint8_t>(i * scan_channels().size() / normal.size());
        node.last = static_cast<uint8_t>((i + 1) * scan_channels().size() / normal.size() - 1);
        node.applied = false;
        node.last_assignment = 0;
    }
}

void Core::send(const Mac& destination, const uint8_t* data, std::size_t length,
                bool force_plaintext) {
    if (!data || !length || length > 250) return;
    if (outbound_.size() == 256) outbound_.pop_front();
    const auto* node = find(destination);
    outbound_.push_back({destination, std::vector<uint8_t>(data, data + length),
                         node && node->secure && !force_plaintext});
}

void Core::send_legacy(const Mac& destination, LegacyType type, uint32_t counter,
                       const std::string& text, bool force_plaintext) {
    const auto message = make_legacy(type, counter, text);
    send(destination, message.data(), message.size(), force_plaintext);
}

void Core::acknowledge(const Mac& destination, Delivery::RecordId id, Delivery::Status status) {
    Delivery::Frame reply;
    reply.type = Delivery::Ack;
    reply.status = status;
    reply.id = id;
    uint8_t wire[Delivery::MaxFrame]{};
    const auto size = Delivery::encode(reply, wire, sizeof(wire));
    if (size) send(destination, wire, size);
}

void Core::assign(Node& node, uint32_t now) {
    if (!node.active || node.external_6g || !node.count) return;
    if (!node.control) {
        if (node.last_assignment && now - node.last_assignment < 1500) return;
        const uint8_t admin[] = {'E','N','O','W',5,
            topology_version_, node.index, node.count, node.first, node.last};
        send(node.mac, admin, sizeof(admin));
        node.last_assignment = now;
        return;
    }
    ClusterControl::Message desired;
    desired.coreSession = session_;
    desired.nodeSession = node.capability.nodeSession;
    desired.range = {topology_version_, node.index, node.count,
                     node.first, node.last};
    ClusterControl::Candidate candidates[MaxNodes]{};
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        std::copy(nodes_[i].mac.begin(), nodes_[i].mac.end(), candidates[i].mac);
        candidates[i].eligible = nodes_[i].used && nodes_[i].active &&
            !nodes_[i].external_6g && nodes_[i].control && nodes_[i].ble_capable;
    }
    ClusterControl::elect(candidates, MaxNodes, ble_owner_.data(), ble_owner_.data());
    desired.ble = node.mac == ble_owner_ && node.ble_capable;
    desired.generation = node.retry.assignment().generation;
    if (!desired.generation || !ClusterControl::same(desired, node.retry.assignment()) ||
        (node.retry.applied() && node.retry.due(now))) {
        if (++control_generation_ == 0) ++control_generation_;
        desired.generation = control_generation_;
        node.retry.configure(desired, now);
    }
    if (!node.retry.due(now)) return;
    uint8_t wire[ClusterControl::WireSize]{};
    if (node.retry.needsHello()) {
        ClusterControl::Hello hello{session_, node.capability.nodeSession, node.capability.request};
        const auto size = ClusterControl::encodeHello(hello, wire, sizeof(wire));
        if (size) send(node.mac, wire, size);
    }
    const auto size = ClusterControl::encode(node.retry.assignment(), wire, sizeof(wire));
    if (size) {
        send(node.mac, wire, size);
        node.retry.queued(now, control_generation_);
        node.last_assignment = now;
    }
}

void Core::receive(const AirFrame& frame, uint32_t now, bool fast_legacy_ack) {
    if (frame.source == mac_ || (frame.destination != mac_ && frame.destination != Broadcast) ||
        frame.payload.size() < 5 || std::memcmp(frame.payload.data(), "ENOW", 4)) return;
    const auto* data = frame.payload.data();
    const auto length = frame.payload.size();
    const auto type = data[4];
    if (encryption_) {
        if (type == static_cast<uint8_t>(LegacyType::CoreRequest)) {
            if (frame.protected_frame) return;
        } else {
            auto* secure_node = find(frame.source);
            if (!secure_node || !secure_node->secure || !frame.protected_frame ||
                frame.packet_number <= secure_node->rx_pn) return;
            secure_node->rx_pn = frame.packet_number;
        }
    } else if (frame.protected_frame) return;
    if (type == ClusterControl::Applied) {
        ClusterControl::Message applied;
        auto* node = find(frame.source);
        if (node && ClusterControl::decode(data, length, applied) &&
            node->retry.acknowledge(applied, now)) {
            node->applied = true;
            node->last_seen = now;
            node->rssi = frame.rssi;
        }
        return;
    }
    if (type == Delivery::Observation) {
        Delivery::Frame delivery;
        if (!Delivery::decode(data, length, delivery) || delivery.type != Delivery::Observation) return;
        // A valid frame from an already joined node proves the link is alive,
        // including when its next heartbeat is lost during channel scanning.
        if (auto* node = find(frame.source); node && node->active) {
            node->last_seen = now;
            node->rssi = frame.rssi;
        }
        const auto old = std::find_if(receipts_.begin(), receipts_.end(), [&](const auto& receipt) {
            return receipt.source == frame.source && Delivery::sameRecord(receipt.id, delivery.id);
        });
        if (old != receipts_.end()) {
            const auto status = old->status == Delivery::Status::Persisted ?
                Delivery::Status::DuplicatePersisted : old->status;
            acknowledge(frame.source, delivery.id, status);
            return;
        }
        const auto pending = std::find_if(awaiting_.begin(), awaiting_.end(), [&](const auto& item) {
            return item.second.source == frame.source &&
                   Delivery::sameRecord(item.second.id, delivery.id);
        });
        if (pending != awaiting_.end()) return;
        if (records_.size() >= 128 || awaiting_.size() >= 128) {
            acknowledge(frame.source, delivery.id, Delivery::Status::RejectedFull);
            return;
        }
        Observation observation;
        if (!parse_observation(delivery.payload, delivery.length, observation)) {
            acknowledge(frame.source, delivery.id, Delivery::Status::RejectedInvalid);
            return;
        }
        observation.source = frame.source;
        observation.reliable = true;
        observation.record_id = delivery.id;
        const auto ticket = next_ticket_++;
        awaiting_.emplace(ticket, Receipt{frame.source, delivery.id, Delivery::Status::Received});
        records_.push_back({std::move(observation),
            std::string(reinterpret_cast<const char*>(delivery.payload), delivery.length), ticket});
        if (auto* node = find(frame.source)) ++node->observations;
        return;
    }
    LegacyMessage legacy;
    if (!parse_legacy(data, length, legacy)) return;
    if (legacy.type == LegacyType::CoreRequest || legacy.type == LegacyType::Heartbeat) {
        const bool external = !encryption_ && external_capability(legacy.text);
        auto* node = touch(frame.source, now, frame.rssi,
                           legacy.type == LegacyType::Heartbeat, external);
        if (!node) return;
        if (legacy.type == LegacyType::CoreRequest && encryption_) {
            node->secure = true;
            node->rx_pn = 0;
        }
        ClusterControl::Capability capability;
        if (ClusterControl::decodeCapability(
                reinterpret_cast<const uint8_t*>(legacy.text.data()), legacy.text.size(), capability)) {
            if (!node->control || node->capability.nodeSession != capability.nodeSession ||
                node->capability.request != capability.request) {
                node->retry = {};
                node->applied = false;
            }
            node->capability = capability;
            node->control = true;
            node->ble_capable = capability.ble;
        }
        if (legacy.type == LegacyType::CoreRequest)
            send_legacy(frame.source, LegacyType::CoreReply, 0, "DELIVERY=2", encryption_);
        if (node->active && !external) assign(*node, now);
        return;
    }
    if (legacy.type == LegacyType::Text && records_.size() < 128) {
        Observation observation;
        if (!parse_observation(reinterpret_cast<const uint8_t*>(legacy.text.data()),
                               legacy.text.size(), observation)) return;
        if (auto* node = find(frame.source); node && node->active) {
            node->last_seen = now;
            node->rssi = frame.rssi;
        }
        observation.source = frame.source;
        observation.legacy_counter = legacy.counter;
        const auto ticket = next_ticket_++;
        const auto type_label = observation.kind == Kind::Wifi6 ? "W6" :
                                observation.kind == Kind::Ble ? "B" : "W";
        const auto frequency = frequency_mhz(observation.kind, observation.channel);
        if (fast_legacy_ack && !encryption_) {
            // The plaintext Pager protocol confirms parsing, not durable storage.
            // Match the C5 Core's receipt timing when no geofence can suppress it.
            send_legacy(frame.source, LegacyType::RecordAck, legacy.counter,
                        std::string(type_label) + "," + std::to_string(frequency));
        } else {
            awaiting_legacy_.emplace(ticket, LegacyReceipt{frame.source, legacy.counter,
                                                            type_label, frequency});
        }
        records_.push_back({std::move(observation), legacy.text, ticket});
        if (auto* node = find(frame.source)) ++node->observations;
    }
}

void Core::service(uint32_t now) {
    bool changed = false;
    for (auto& node : nodes_) if (node.used) {
        const auto timeout = node.control ? ClusterControl::LivenessMs : 60000u;
        if (now - node.last_seen > timeout) {
            changed |= node.active && !node.external_6g;
            node = {};
        }
    }
    if (changed) topology_changed();
    for (auto& node : nodes_) if (node.used && node.active && !node.external_6g) assign(node, now);
}

bool Core::take_outbound(Outbound& frame) {
    if (outbound_.empty()) return false;
    frame = std::move(outbound_.front());
    outbound_.pop_front();
    return true;
}
bool Core::take_record(PendingRecord& record) {
    if (records_.empty()) return false;
    record = std::move(records_.front());
    records_.pop_front();
    return true;
}
void Core::complete(uint64_t ticket, Delivery::Status status) {
    const auto legacy = awaiting_legacy_.find(ticket);
    if (legacy != awaiting_legacy_.end()) {
        // C5's plaintext Pager path acknowledges a parsed record on receipt,
        // including one later rejected for missing GPS. A geofence suppresses it.
        if (status != Delivery::Status::RejectedGeofence)
            send_legacy(legacy->second.source, LegacyType::RecordAck,
                        legacy->second.counter, legacy->second.type + "," +
                        std::to_string(legacy->second.frequency));
        awaiting_legacy_.erase(legacy);
        return;
    }
    const auto pending = awaiting_.find(ticket);
    if (pending != awaiting_.end()) {
        auto receipt = pending->second;
        receipt.status = status;
        // A node must be able to retry the same observation after GPS returns
        // or storage recovers. Only terminal outcomes belong in the receipt set.
        if (status == Delivery::Status::Persisted ||
            status == Delivery::Status::DuplicatePersisted ||
            status == Delivery::Status::SuppressedObservation ||
            status == Delivery::Status::RejectedInvalid ||
            status == Delivery::Status::RejectedGeofence) {
            if (receipts_.size() >= ReceiptCapacity) receipts_.pop_front();
            receipts_.push_back(receipt);
        }
        awaiting_.erase(pending);
        acknowledge(receipt.source, receipt.id, status);
    }
}
std::vector<NodeView> Core::nodes(uint32_t now) const {
    std::vector<NodeView> result;
    for (const auto& node : nodes_) if (node.used && node.active)
        result.push_back({node.mac, node.active, node.external_6g, node.control,
            node.applied, node.ble_capable,
            node.applied && node.retry.assignment().ble,
            node.first, node.last, node.index,
            node.count, now - node.last_seen, node.observations, node.rssi});
    return result;
}
std::size_t Core::active_nodes() const {
    return std::count_if(nodes_.begin(), nodes_.end(), [](const Node& n) { return n.used && n.active; });
}

} // namespace platform::cluster
