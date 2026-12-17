// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_names.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

#if defined(__linux__)
#include <arpa/inet.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace platform::lan {
namespace {

unsigned u16(const std::uint8_t* data, std::size_t offset) {
    return (static_cast<unsigned>(data[offset]) << 8) | data[offset + 1];
}

std::string dns_name(const std::uint8_t* data, std::size_t size,
                     std::size_t& offset) {
    std::string name;
    auto position = offset;
    bool jumped = false;
    for (unsigned step = 0; step < 128; ++step) {
        if (position >= size) return {};
        const auto length = data[position++];
        if (!length) {
            if (!jumped) offset = position;
            return name;
        }
        if ((length & 0xc0) == 0xc0) {
            if (position >= size) return {};
            const auto pointer = ((static_cast<unsigned>(length) & 0x3f) << 8) |
                                 data[position++];
            if (pointer >= size) return {};
            if (!jumped) offset = position;
            jumped = true;
            position = pointer;
            continue;
        }
        if (length > 63 || position + length > size || name.size() + length > 250) return {};
        if (!name.empty()) name += '.';
        for (unsigned index = 0; index < length; ++index) {
            const auto ch = data[position++];
            if (ch < 32 || ch > 126) return {};
            name += static_cast<char>(ch);
        }
        if (!jumped) offset = position;
    }
    return {};
}

std::vector<std::uint8_t> ptr_query(const std::string& name, unsigned id) {
    std::vector<std::uint8_t> packet(12, 0);
    packet[0] = static_cast<std::uint8_t>(id >> 8);
    packet[1] = static_cast<std::uint8_t>(id);
    packet[2] = id ? 1 : 0; // Recursion desired only for unicast DNS.
    packet[5] = 1;
    std::size_t start = 0;
    while (start < name.size()) {
        const auto end = name.find('.', start);
        const auto stop = end == std::string::npos ? name.size() : end;
        if (stop == start || stop - start > 63) return {};
        packet.push_back(static_cast<std::uint8_t>(stop - start));
        packet.insert(packet.end(), name.begin() + static_cast<std::ptrdiff_t>(start),
                      name.begin() + static_cast<std::ptrdiff_t>(stop));
        start = stop + 1;
    }
    packet.insert(packet.end(), {0, 0, 12, 0, 1}); // PTR, IN.
    return packet;
}

std::string reverse_name(const std::string& ip) {
    unsigned a{}, b{}, c{}, d{};
    char extra{};
    if (std::sscanf(ip.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 ||
        a > 255 || b > 255 || c > 255 || d > 255) return {};
    return std::to_string(d) + "." + std::to_string(c) + "." +
        std::to_string(b) + "." + std::to_string(a) + ".in-addr.arpa";
}

#if defined(__linux__) && !USE_DESKTOP
struct Socket {
    int fd{-1};
    ~Socket() { if (fd >= 0) close(fd); }
};

std::string resolver_ip() {
    std::ifstream input("/etc/resolv.conf");
    std::string line;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        std::string key, value;
        if (row >> key >> value && key == "nameserver") {
            in_addr address{};
            if (inet_pton(AF_INET, value.c_str(), &address) == 1) return value;
        }
    }
    return {};
}

std::vector<DnsPtr> read_replies(int fd, const std::string& source_ip, int wait_ms) {
    std::vector<DnsPtr> records;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        pollfd pfd{fd, POLLIN, 0};
        if (poll(&pfd, 1, static_cast<int>(std::max<std::int64_t>(1, left))) <= 0) break;
        if (!(pfd.revents & POLLIN)) continue;
        std::array<std::uint8_t, 4096> buffer{};
        sockaddr_in sender{};
        socklen_t length = sizeof(sender);
        const auto count = recvfrom(fd, buffer.data(), buffer.size(), 0,
                                    reinterpret_cast<sockaddr*>(&sender), &length);
        char address[INET_ADDRSTRLEN]{};
        if (count <= 0 || !inet_ntop(AF_INET, &sender.sin_addr, address, sizeof(address)) ||
            source_ip != address) continue;
        auto parsed = parse_dns_ptr_answers(buffer.data(), static_cast<std::size_t>(count));
        records.insert(records.end(), parsed.begin(), parsed.end());
    }
    return records;
}

void send_query(int fd, const sockaddr_in& destination, const std::string& name, unsigned id) {
    const auto packet = ptr_query(name, id);
    if (!packet.empty()) (void)sendto(fd, packet.data(), packet.size(), 0,
        reinterpret_cast<const sockaddr*>(&destination), sizeof(destination));
}
#endif

} // namespace

std::vector<DnsPtr> parse_dns_ptr_answers(const std::uint8_t* data, std::size_t size) {
    std::vector<DnsPtr> result;
    if (!data || size < 12 || !(data[2] & 0x80)) return result;
    std::size_t offset = 12;
    const auto question_count = u16(data, 4);
    const auto record_count = u16(data, 6) + u16(data, 8) + u16(data, 10);
    if (question_count > 128 || record_count > 256) return result;
    for (unsigned question = 0; question < question_count; ++question) {
        if (dns_name(data, size, offset).empty() || offset + 4 > size) return {};
        offset += 4;
    }
    for (unsigned record = 0; record < record_count; ++record) {
        const auto owner = dns_name(data, size, offset);
        if (owner.empty() || offset + 10 > size) return result;
        const auto type = u16(data, offset);
        const auto length = u16(data, offset + 8);
        offset += 10;
        if (offset + length > size) return result;
        if (type == 12) {
            auto target_offset = offset;
            const auto target = dns_name(data, size, target_offset);
            if (!target.empty()) result.push_back({owner, target});
        }
        offset += length;
    }
    return result;
}

HostIdentity resolve_host_identity(const Interface& iface, const std::string& ip) {
    HostIdentity identity;
#if defined(__linux__) && !USE_DESKTOP
    const auto reverse = reverse_name(ip);
    if (reverse.empty() || iface.name.empty() || iface.name.size() >= IFNAMSIZ) return identity;
    in_addr local{};
    if (inet_pton(AF_INET, iface.address.c_str(), &local) != 1) return identity;
    const auto resolver = resolver_ip();
    if (!resolver.empty()) {
        Socket socket{::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
        if (socket.fd >= 0 && setsockopt(socket.fd, SOL_SOCKET, SO_BINDTODEVICE,
                iface.name.c_str(), iface.name.size() + 1) == 0) {
            sockaddr_in bind_address{};
            bind_address.sin_family = AF_INET;
            bind_address.sin_addr = local;
            sockaddr_in target{};
            target.sin_family = AF_INET;
            target.sin_port = htons(53);
            if (bind(socket.fd, reinterpret_cast<sockaddr*>(&bind_address),
                     sizeof(bind_address)) == 0 &&
                inet_pton(AF_INET, resolver.c_str(), &target.sin_addr) == 1) {
                send_query(socket.fd, target, reverse, 0x4d52);
                for (const auto& ptr : read_replies(socket.fd, resolver, 450))
                    if (ptr.owner == reverse) identity.dns_ptr = ptr.target;
            }
        }
    }
    Socket socket{::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
    if (socket.fd < 0) return identity;
    const int reuse = 1;
    (void)setsockopt(socket.fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    (void)setsockopt(socket.fd, SOL_SOCKET, SO_REUSEPORT, &reuse, sizeof(reuse));
    if (setsockopt(socket.fd, SOL_SOCKET, SO_BINDTODEVICE,
                   iface.name.c_str(), iface.name.size() + 1) != 0) return identity;
    sockaddr_in bind_address{};
    bind_address.sin_family = AF_INET;
    bind_address.sin_port = htons(5353);
    bind_address.sin_addr.s_addr = INADDR_ANY;
    if (bind(socket.fd, reinterpret_cast<sockaddr*>(&bind_address), sizeof(bind_address)) != 0)
        return identity;
    ip_mreq membership{};
    inet_pton(AF_INET, "224.0.0.251", &membership.imr_multiaddr);
    membership.imr_interface = local;
    if (setsockopt(socket.fd, IPPROTO_IP, IP_ADD_MEMBERSHIP,
                   &membership, sizeof(membership)) != 0) return identity;
    (void)setsockopt(socket.fd, IPPROTO_IP, IP_MULTICAST_IF, &local, sizeof(local));
    sockaddr_in multicast{};
    multicast.sin_family = AF_INET;
    multicast.sin_port = htons(5353);
    multicast.sin_addr = membership.imr_multiaddr;
    send_query(socket.fd, multicast, reverse, 0);
    send_query(socket.fd, multicast, "_services._dns-sd._udp.local", 0);
    std::set<std::string> types;
    for (const auto& ptr : read_replies(socket.fd, ip, 500)) {
        if (ptr.owner == reverse) identity.mdns_ptr = ptr.target;
        if (ptr.owner == "_services._dns-sd._udp.local" && types.size() < 24)
            types.insert(ptr.target);
    }
    for (const auto& type : types) send_query(socket.fd, multicast, type, 0);
    std::set<std::string> services;
    for (const auto& ptr : read_replies(socket.fd, ip, 500)) {
        if (types.count(ptr.owner) && services.size() < 12) services.insert(ptr.target);
    }
    identity.advertised_services.assign(services.begin(), services.end());
#else
    (void)iface; (void)ip;
#endif
    return identity;
}

} // namespace platform::lan
