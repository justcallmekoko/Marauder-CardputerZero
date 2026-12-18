// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform::lan {

enum DiscoveryMethod : unsigned {
    Arp = 1u << 0,
    Icmp = 1u << 1,
    Tcp = 1u << 2,
};
constexpr unsigned AllDiscoveryMethods = Arp | Icmp | Tcp;
unsigned available_discovery_methods();
std::string discovery_method_names(unsigned methods);

struct Interface {
    std::string name;
    std::string address;
    std::string netmask;
    bool default_route{};
};

struct Port {
    unsigned number{};
    std::string service;
};

struct Host {
    std::string ip;
    std::string mac;
    std::string discovery;
    std::vector<Port> open_ports;
    std::string os_hint{"Inconclusive"};
    std::string os_evidence{"No fingerprint evidence yet"};
    std::string device_type{"Unclassified"};
    unsigned os_confidence{};
    unsigned observed_ttl{};
    bool ports_scanned{};
    unsigned ports_checked{};
    unsigned ports_total{};
    unsigned ports_refused{};
    unsigned ports_no_response{};
    unsigned ports_errors{};
    std::string ports_interface;
    std::string ports_observed_at;
    std::string ports_scope;
    std::string dns_ptr;
    std::string mdns_ptr;
    std::vector<std::string> advertised_services;
    bool identity_checked{};
};

struct Snapshot {
    std::vector<Host> hosts;
    std::string status;
    unsigned tested{};
    unsigned total{};
    bool scanning{};
    bool probing_ports{};
    bool service_scan{};
    bool inspecting_service{};
    bool inspecting_identity{};
    std::string identity_ip;
    std::string inspecting_ip;
    unsigned inspecting_port{};
    std::vector<std::string> service_lines;
    std::string probing_ip;
    std::string port_scope;
    unsigned port_checked{};
    unsigned port_total{};
    std::uint64_t generation{};
};

std::vector<Interface> interfaces();
std::vector<std::string> scan_addresses(const Interface& iface);
const char* service_name(unsigned port);
std::vector<unsigned> important_ports();
std::vector<unsigned> parse_custom_ports(const std::string& text, std::string& error);
struct OsFingerprint {
    std::string name{"Inconclusive"};
    unsigned confidence{}; // Rule-based evidence score, not a calibrated probability.
    std::string evidence{"No OS-specific evidence yet"};
};
OsFingerprint fingerprint_os(const std::vector<Port>& ports,
                             const std::string& banners = {}, unsigned reply_ttl = 0);
std::string device_type_from_ports(const std::vector<Port>& ports);

// Owns bounded workers. All reads are snapshots; no UI object is touched off-thread.
class Session {
public:
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session() = default;
    void start(Interface iface, unsigned methods);
    bool start_services(Interface iface, std::vector<unsigned> ports, std::string scope);
    void stop();
    void cancel_ports();
    void cancel_service();
    void cancel_identity();
    bool inspect(std::string ip, std::vector<unsigned> ports, std::string scope);
    bool inspect_service(std::string ip, unsigned port);
    bool inspect_identity(std::string ip);
    bool observe_passive(const Interface& iface, const std::string& ip,
                         const std::string& mac, const std::string& protocol);
    Snapshot snapshot() const;
private:
    void discover(Interface iface, unsigned methods);
    void discover_services(Interface iface, std::vector<unsigned> ports);
    void probe_ports(std::string ip, std::vector<unsigned> ports);
    void probe_service(std::string ip, unsigned port);
    void probe_identity(std::string ip);
    mutable std::mutex mutex_;
    Interface iface_;
    Snapshot state_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> port_cancel_{false};
    std::atomic<bool> service_cancel_{false};
    std::thread discovery_thread_;
    std::thread ports_thread_;
    std::thread service_thread_;
    std::thread identity_thread_;
    std::atomic<bool> identity_cancel_{false};
};

} // namespace platform::lan
