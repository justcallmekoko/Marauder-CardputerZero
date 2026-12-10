// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cluster_protocol.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace platform::cluster {

inline constexpr std::size_t ReceiptCapacity = 8192;

struct DurableReceipt {
    Mac source{};
    Delivery::RecordId id{};
    Delivery::Status status{Delivery::Status::None};
};

// Bounded, fsynced receipt ring for v2 observations. Restored receipts let a
// restarted Core answer a node retry without writing the same row to a new CSV.
class ReceiptStore {
public:
    ReceiptStore() = default;
    ~ReceiptStore();
    ReceiptStore(const ReceiptStore&) = delete;
    ReceiptStore& operator=(const ReceiptStore&) = delete;

    bool open(std::vector<DurableReceipt>& restored);
    bool append(const DurableReceipt& receipt);
    void close();

private:
    int fd_{-1};
    uint64_t generation_{1};
};

} // namespace platform::cluster
