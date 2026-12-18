// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "lan_recon.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace platform::lantools {

struct ActivityEvent {
    std::int64_t time{};
    std::string protocol, ip, mac, summary;
};
struct ActivitySnapshot {
    std::vector<ActivityEvent> events;
    std::string status;
    unsigned total{}, devices{};
    bool running{};
    std::uint64_t generation{};
};
class ActivitySession {
public:
    ~ActivitySession();
    bool start(const lan::Interface& iface);
    void stop();
    ActivitySnapshot snapshot() const;
private:
    void receive(int fd);
    mutable std::mutex mutex_;
    ActivitySnapshot state_;
    std::set<std::string> seen_;
    std::atomic<bool> cancel_{false};
    int fd_{-1};
    std::thread thread_;
};

enum UdpService : unsigned { Dns = 1, Ntp = 2, Coap = 4 };
constexpr unsigned AllUdpServices = Dns | Ntp | Coap;
struct UdpResult {
    std::string ip, service, detail;
    unsigned port{};
};
struct UdpSnapshot {
    std::vector<UdpResult> results;
    std::string status;
    unsigned tested{}, total{}, closed{}, no_reply{}, unexpected{}, errors{};
    bool running{};
    std::uint64_t generation{};
};
bool valid_dns_reply(const std::vector<std::uint8_t>& data, std::uint16_t id);
bool valid_ntp_reply(const std::vector<std::uint8_t>& data,
                     const std::vector<std::uint8_t>& request);
bool valid_coap_reply(const std::vector<std::uint8_t>& data,
                      const std::vector<std::uint8_t>& request);
class UdpSession {
public:
    ~UdpSession();
    bool start(lan::Interface iface, unsigned services);
    void stop();
    UdpSnapshot snapshot() const;
private:
    void scan(lan::Interface iface, unsigned services);
    mutable std::mutex mutex_;
    UdpSnapshot state_;
    std::atomic<bool> cancel_{false};
    std::thread thread_;
};
} // namespace platform::lantools
