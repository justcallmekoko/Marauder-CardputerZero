// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <mutex>
#include <string>
#include <unordered_set>

namespace platform {
namespace detail {
inline std::mutex& bluetooth_adapter_lease_mutex() {
    static std::mutex mutex;
    return mutex;
}
inline std::unordered_set<std::string>& bluetooth_adapter_leases() {
    static std::unordered_set<std::string> leases;
    return leases;
}
} // namespace detail

// Process-wide parent lease shared by BlueZ advertising, targeted GATT, and raw
// HCI backends. Privileged helpers still enforce their own OS-level ownership.
class BluetoothAdapterLease {
public:
    BluetoothAdapterLease() = default;
    BluetoothAdapterLease(const BluetoothAdapterLease&) = delete;
    BluetoothAdapterLease& operator=(const BluetoothAdapterLease&) = delete;
    ~BluetoothAdapterLease() { release(); }

    bool acquire(const std::string& stable_id) {
        if (held_ || stable_id.empty()) return false;
        std::lock_guard<std::mutex> lock(detail::bluetooth_adapter_lease_mutex());
        if (!detail::bluetooth_adapter_leases().insert(stable_id).second) return false;
        stable_id_ = stable_id;
        held_ = true;
        return true;
    }

    void release() noexcept {
        if (!held_) return;
        std::lock_guard<std::mutex> lock(detail::bluetooth_adapter_lease_mutex());
        detail::bluetooth_adapter_leases().erase(stable_id_);
        stable_id_.clear();
        held_ = false;
    }

    bool held() const noexcept { return held_; }

private:
    std::string stable_id_;
    bool held_{};
};
} // namespace platform
