// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_tools.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <utility>

#if defined(__linux__) && !USE_DESKTOP
#include <arpa/inet.h>
#include <cerrno>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace platform::lantools {
namespace {
constexpr std::size_t MaxEvents = 100;
constexpr std::size_t MaxDevices = 2048;

std::vector<std::uint8_t> request_for(unsigned service, std::uint16_t id) {
    if (service == Dns) {
        // Standard root NS query; a refusal is still a valid DNS response.
        return {static_cast<std::uint8_t>(id >> 8), static_cast<std::uint8_t>(id),
                0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1};
    }
    if (service == Ntp) {
        std::vector<std::uint8_t> bytes(48);
        bytes[0] = 0x23; // NTP v4 client.
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto seconds = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::seconds>(now).count() + 2208988800LL);
        const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() % 1000000000LL;
        const auto fraction = static_cast<std::uint32_t>((nanos << 32) / 1000000000LL) ^ id;
        for (unsigned i = 0; i < 4; ++i) {
            bytes[40 + i] = static_cast<std::uint8_t>(seconds >> (24 - i * 8));
            bytes[44 + i] = static_cast<std::uint8_t>(fraction >> (24 - i * 8));
        }
        return bytes;
    }
    // CoAP confirmable GET / with a two-byte token.
    return {0x42, 0x01, static_cast<std::uint8_t>(id >> 8), static_cast<std::uint8_t>(id),
            static_cast<std::uint8_t>(id >> 8), static_cast<std::uint8_t>(id)};
}

bool valid_reply(unsigned service, const std::vector<std::uint8_t>& reply,
                 const std::vector<std::uint8_t>& request, std::string& detail) {
    if (service == Dns && valid_dns_reply(reply,
        static_cast<std::uint16_t>((request[0] << 8) | request[1]))) {
        detail = "DNS response code " + std::to_string(reply[3] & 15);
        return true;
    }
    if (service == Ntp && valid_ntp_reply(reply, request)) {
        detail = "NTP server reply";
        return true;
    }
    if (service == Coap && valid_coap_reply(reply, request)) {
        detail = "CoAP " + std::to_string(reply[1] >> 5) + "." +
                 std::to_string(reply[1] & 31);
        return true;
    }
    return false;
}

const char* service_name(unsigned service) {
    return service == Dns ? "DNS" : service == Ntp ? "NTP" : "CoAP";
}
unsigned service_port(unsigned service) {
    return service == Dns ? 53 : service == Ntp ? 123 : 5683;
}

enum class ProbeResult { Answer, Closed, NoReply, Unexpected, Error };
#if defined(__linux__) && !USE_DESKTOP
ProbeResult probe(const lan::Interface& iface, const std::string& ip, unsigned service,
                  std::string& detail) {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return ProbeResult::Error;
    const auto finish = [&](ProbeResult result) { close(fd); return result; };
    if (iface.name.empty() || iface.name.size() >= IFNAMSIZ ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, iface.name.c_str(),
                   static_cast<socklen_t>(iface.name.size() + 1)) != 0) return finish(ProbeResult::Error);
    const int direct = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_DONTROUTE, &direct, sizeof(direct)) != 0)
        return finish(ProbeResult::Error);
    sockaddr_in local{}, remote{};
    local.sin_family = remote.sin_family = AF_INET;
    remote.sin_port = htons(static_cast<std::uint16_t>(service_port(service)));
    if (inet_pton(AF_INET, iface.address.c_str(), &local.sin_addr) != 1 ||
        inet_pton(AF_INET, ip.c_str(), &remote.sin_addr) != 1 ||
        bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0 ||
        connect(fd, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) != 0)
        return finish(ProbeResult::Error);
    const auto id = static_cast<std::uint16_t>(
        std::hash<std::string>{}(ip) ^ static_cast<unsigned>(service) ^
        static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto request = request_for(service, id);
    if (send(fd, request.data(), request.size(), 0) != static_cast<ssize_t>(request.size()))
        return finish(ProbeResult::Error);
    pollfd waiting{fd, static_cast<short>(POLLIN | POLLERR), 0};
    const auto ready = poll(&waiting, 1, 300);
    if (ready <= 0) return finish(ready == 0 ? ProbeResult::NoReply : ProbeResult::Error);
    std::array<std::uint8_t, 512> buffer{};
    const auto length = recv(fd, buffer.data(), buffer.size(), MSG_DONTWAIT);
    if (length < 0)
        return finish(errno == ECONNREFUSED ? ProbeResult::Closed :
                      (errno == EAGAIN || errno == EWOULDBLOCK) ? ProbeResult::NoReply : ProbeResult::Error);
    std::vector<std::uint8_t> reply(buffer.begin(), buffer.begin() + length);
    return finish(valid_reply(service, reply, request, detail) ? ProbeResult::Answer : ProbeResult::Unexpected);
}
#else
ProbeResult probe(const lan::Interface&, const std::string&, unsigned, std::string&) {
    return ProbeResult::Error;
}
#endif
} // namespace

bool valid_dns_reply(const std::vector<std::uint8_t>& bytes, std::uint16_t id) {
    return bytes.size() >= 12 && bytes[0] == (id >> 8) && bytes[1] == (id & 255) &&
           (bytes[2] & 0x80) && (bytes[2] & 0x78) == 0 && bytes[4] == 0 && bytes[5] == 1;
}
bool valid_ntp_reply(const std::vector<std::uint8_t>& bytes,
                     const std::vector<std::uint8_t>& request) {
    return bytes.size() >= 48 && request.size() >= 48 &&
           (bytes[0] & 7) == 4 && (bytes[0] & 0x38) >= 0x18 &&
           std::equal(request.begin() + 40, request.begin() + 48, bytes.begin() + 24);
}
bool valid_coap_reply(const std::vector<std::uint8_t>& bytes,
                      const std::vector<std::uint8_t>& request) {
    return bytes.size() >= 6 && request.size() >= 6 && bytes[0] >> 6 == 1 &&
           (bytes[0] & 15) == 2 && bytes[1] >> 5 >= 2 &&
           bytes[4] == request[4] && bytes[5] == request[5];
}

ActivitySession::~ActivitySession() { stop(); }
bool ActivitySession::start(const lan::Interface& iface) {
    stop();
#if defined(__linux__) && !USE_DESKTOP
    if (iface.name.empty() || iface.name.size() >= IFNAMSIZ) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    sockaddr_un endpoint{};
    endpoint.sun_family = AF_UNIX;
    std::strncpy(endpoint.sun_path, "/run/marauder-radio.sock", sizeof(endpoint.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&endpoint), sizeof(endpoint)) != 0) {
        close(fd);
        return false;
    }
    const std::string request = "OPEN\tlan-activity\t" + iface.name + "\n";
    if (send(fd, request.data(), request.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(request.size())) {
        close(fd);
        return false;
    }
    { std::lock_guard guard(mutex_); state_ = {}; seen_.clear(); state_.running = true;
      state_.status = "Starting " + iface.name; }
    cancel_ = false;
    fd_ = fd;
    thread_ = std::thread(&ActivitySession::receive, this, fd);
    return true;
#else
    (void)iface;
    return false;
#endif
}
void ActivitySession::stop() {
    cancel_ = true;
#if defined(__linux__) && !USE_DESKTOP
    if (fd_ >= 0) shutdown(fd_, SHUT_RDWR);
#endif
    if (thread_.joinable()) thread_.join();
#if defined(__linux__) && !USE_DESKTOP
    if (fd_ >= 0) close(fd_);
#endif
    fd_ = -1;
    std::lock_guard guard(mutex_);
    if (state_.running || state_.status == "Listening for LAN announcements" ||
        state_.status.rfind("Starting ", 0) == 0) {
        state_.running = false; state_.status = "Paused"; ++state_.generation;
    }
}
ActivitySnapshot ActivitySession::snapshot() const {
    std::lock_guard guard(mutex_);
    return state_;
}
void ActivitySession::receive(int fd) {
#if defined(__linux__) && !USE_DESKTOP
    std::string pending;
    std::array<char, 1024> buffer{};
    while (!cancel_) {
        pollfd waiting{fd, POLLIN, 0};
        const auto ready = poll(&waiting, 1, 250);
        if (ready < 0) break;
        if (ready > 0 && !(waiting.revents & POLLIN) &&
            (waiting.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
        if (!ready || !(waiting.revents & POLLIN)) continue;
        const auto length = recv(fd, buffer.data(), buffer.size(), 0);
        if (length <= 0) break;
        pending.append(buffer.data(), static_cast<std::size_t>(length));
        for (;;) {
            const auto newline = pending.find('\n');
            if (newline == std::string::npos) break;
            const auto line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            if (line == "STATE\trunning") {
                std::lock_guard guard(mutex_);
                state_.running = true; state_.status = "Listening for LAN announcements"; ++state_.generation;
                continue;
            }
            if (line.rfind("STATE\terror\t", 0) == 0) {
                std::lock_guard guard(mutex_);
                state_.status = line.substr(12, 96); ++state_.generation;
                continue;
            }
            if (line.rfind("EVENT\t", 0) != 0) continue;
            std::array<std::string, 6> fields{};
            std::size_t begin = 0;
            bool valid = true;
            for (unsigned i = 0; i < 5; ++i) {
                const auto tab = line.find('\t', begin);
                if (tab == std::string::npos) { valid = false; break; }
                fields[i] = line.substr(begin, tab - begin);
                begin = tab + 1;
            }
            if (!valid) continue;
            fields[5] = line.substr(begin);
            if (fields[2].size() > 16 || fields[3].size() > 46 ||
                fields[4].size() > 17 || fields[5].size() > 72) continue;
            ActivityEvent event{};
            try { event.time = std::stoll(fields[1]); } catch (...) { continue; }
            event.protocol = fields[2]; event.ip = fields[3];
            event.mac = fields[4]; event.summary = fields[5];
            std::lock_guard guard(mutex_);
            if (state_.events.size() >= MaxEvents) state_.events.erase(state_.events.begin());
            state_.events.push_back(std::move(event));
            if (seen_.size() < MaxDevices && !fields[4].empty()) seen_.insert(fields[4]);
            state_.devices = static_cast<unsigned>(seen_.size());
            ++state_.total; ++state_.generation;
        }
        // Bound only an unterminated line. Complete events above must be
        // consumed before any oversized fragment is discarded.
        if (pending.size() > 4096) pending.clear();
    }
    std::lock_guard guard(mutex_);
    if (!cancel_ && state_.status.rfind("Starting", 0) == 0)
        state_.status = "LAN listener could not start";
    else if (!cancel_ && state_.status == "Listening for LAN announcements")
        state_.status = "LAN listener ended";
    state_.running = false; ++state_.generation;
#else
    (void)fd;
#endif
}

UdpSession::~UdpSession() { stop(); }
bool UdpSession::start(lan::Interface iface, unsigned services) {
    stop();
    if (!(services & AllUdpServices) || (services & ~AllUdpServices) || lan::scan_addresses(iface).empty())
        return false;
    { std::lock_guard guard(mutex_); state_ = {}; state_.running = true; state_.status = "Probing UDP services"; ++state_.generation; }
    cancel_ = false;
    thread_ = std::thread(&UdpSession::scan, this, std::move(iface), services);
    return true;
}
void UdpSession::stop() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    std::lock_guard guard(mutex_);
    if (state_.running) { state_.running = false; state_.status = "Stopped"; ++state_.generation; }
}
UdpSnapshot UdpSession::snapshot() const {
    std::lock_guard guard(mutex_);
    return state_;
}
void UdpSession::scan(lan::Interface iface, unsigned services) {
    struct Task { std::string ip; unsigned service; };
    std::vector<Task> tasks;
    for (const auto& ip : lan::scan_addresses(iface))
        for (const auto service : {Dns, Ntp, Coap})
            if (services & service) tasks.push_back({ip, service});
    { std::lock_guard guard(mutex_); state_.total = static_cast<unsigned>(tasks.size()); ++state_.generation; }
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> workers;
    for (unsigned index = 0; index < std::min<std::size_t>(8, tasks.size()); ++index)
        workers.emplace_back([&, this] {
            while (!cancel_) {
                const auto item = next.fetch_add(1);
                if (item >= tasks.size()) return;
                std::string detail;
                const auto result = probe(iface, tasks[item].ip, tasks[item].service, detail);
                std::lock_guard guard(mutex_);
                ++state_.tested;
                if (result == ProbeResult::Answer)
                    state_.results.push_back({tasks[item].ip, service_name(tasks[item].service),
                                              std::move(detail), service_port(tasks[item].service)});
                else if (result == ProbeResult::Closed) ++state_.closed;
                else if (result == ProbeResult::NoReply) ++state_.no_reply;
                else if (result == ProbeResult::Unexpected) ++state_.unexpected;
                else ++state_.errors;
                ++state_.generation;
            }
        });
    for (auto& worker : workers) worker.join();
    std::lock_guard guard(mutex_);
    state_.running = false;
    state_.status = cancel_ ? "Stopped" :
        state_.errors == state_.tested && state_.tested ? "Interface probe failed" : "Scan complete";
    ++state_.generation;
}
} // namespace platform::lantools
