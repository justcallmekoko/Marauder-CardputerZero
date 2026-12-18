// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_recon.h"
#include "lan_service_probe.h"
#include "lan_names.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>
#include <utility>

#if defined(__linux__)
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/ip_icmp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace platform::lan {
namespace {

bool ipv4(const std::string& text, std::uint32_t& out) {
    unsigned a{}, b{}, c{}, d{};
    char extra{};
    if (std::sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 ||
        a > 255 || b > 255 || c > 255 || d > 255) return false;
    out = (a << 24) | (b << 16) | (c << 8) | d;
    return true;
}

std::string address_text(std::uint32_t address) {
    return std::to_string(address >> 24) + "." +
        std::to_string((address >> 16) & 255) + "." +
        std::to_string((address >> 8) & 255) + "." +
        std::to_string(address & 255);
}

std::string local_timestamp() {
    const auto now = std::time(nullptr);
    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &now);
#else
    localtime_r(&now, &parts);
#endif
    char buffer[24]{};
    std::strftime(buffer, sizeof(buffer), "%m/%d %H:%M", &parts);
    return buffer;
}

#if defined(__linux__)
bool bind_to_interface(int fd, const std::string& name) {
    if (name.empty() || name.size() >= IFNAMSIZ ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, name.c_str(),
                   static_cast<socklen_t>(name.size() + 1)) != 0) return false;
    // Both onboard interfaces can share a /24, while Linux keeps only eth0's
    // connected route. These probes are limited to the selected local subnet,
    // so bypass its gateway and resolve the target on this link instead.
    const int direct = 1;
    return setsockopt(fd, SOL_SOCKET, SO_DONTROUTE, &direct, sizeof(direct)) == 0;
}

std::string arp_mac(const std::string& ip, const std::string& iface) {
    std::ifstream file("/proc/net/arp");
    std::string line;
    std::getline(file, line);
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string address, hwtype, flags, mac, mask, device;
        if (row >> address >> hwtype >> flags >> mac >> mask >> device &&
            address == ip && device == iface && flags == "0x2" &&
            mac != "00:00:00:00:00:00") return mac;
    }
    return {};
}

bool arp_probe(const Interface& iface, const std::string& ip, const std::atomic<bool>& cancel) {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    if (!bind_to_interface(fd, iface.name)) { close(fd); return false; }
    sockaddr_in local{}, remote{};
    local.sin_family = remote.sin_family = AF_INET;
    remote.sin_port = htons(9);
    if (inet_pton(AF_INET, iface.address.c_str(), &local.sin_addr) != 1 ||
        inet_pton(AF_INET, ip.c_str(), &remote.sin_addr) != 1 ||
        bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        close(fd); return false;
    }
    // A local UDP send asks the kernel to resolve the neighbor. No raw socket is needed.
    static constexpr char marker = 0;
    (void)sendto(fd, &marker, 1, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&remote), sizeof(remote));
    close(fd);
    for (int elapsed = 0; elapsed < 120 && !cancel; elapsed += 10) {
        if (!arp_mac(ip, iface.name).empty()) return true;
        poll(nullptr, 0, 10);
    }
    return !arp_mac(ip, iface.name).empty();
}

bool icmp_probe(const Interface& iface, const std::string& ip, std::uint16_t sequence,
                unsigned* reply_ttl = nullptr) {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_ICMP);
    if (fd < 0) return false;
    if (!bind_to_interface(fd, iface.name)) { close(fd); return false; }
    const int receive_ttl = 1;
    (void)setsockopt(fd, IPPROTO_IP, IP_RECVTTL, &receive_ttl, sizeof(receive_ttl));
    sockaddr_in local{}, remote{};
    local.sin_family = remote.sin_family = AF_INET;
    if (inet_pton(AF_INET, iface.address.c_str(), &local.sin_addr) != 1 ||
        inet_pton(AF_INET, ip.c_str(), &remote.sin_addr) != 1 ||
        bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        close(fd); return false;
    }
    icmphdr request{};
    request.type = ICMP_ECHO;
    request.un.echo.sequence = htons(sequence);
    // Linux ping sockets assign the identifier and checksum for each socket.
    if (sendto(fd, &request, sizeof(request), 0,
               reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) != sizeof(request)) {
        close(fd); return false;
    }
    pollfd pfd{fd, POLLIN, 0};
    bool answered = false;
    if (poll(&pfd, 1, 130) > 0 && (pfd.revents & POLLIN)) {
        icmphdr reply{};
        sockaddr_in sender{};
        std::array<char, CMSG_SPACE(sizeof(int))> control{};
        iovec data{&reply, sizeof(reply)};
        msghdr message{};
        message.msg_name = &sender;
        message.msg_namelen = sizeof(sender);
        message.msg_iov = &data;
        message.msg_iovlen = 1;
        message.msg_control = control.data();
        message.msg_controllen = control.size();
        const auto count = recvmsg(fd, &message, 0);
        answered = count >= static_cast<ssize_t>(sizeof(reply)) &&
                   reply.type == ICMP_ECHOREPLY && reply.un.echo.sequence == htons(sequence) &&
                   sender.sin_addr.s_addr == remote.sin_addr.s_addr;
        if (answered && reply_ttl) {
            for (auto* header = CMSG_FIRSTHDR(&message); header;
                 header = CMSG_NXTHDR(&message, header)) {
                if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_TTL &&
                    header->cmsg_len >= CMSG_LEN(sizeof(int))) {
                    const auto ttl = *reinterpret_cast<const int*>(CMSG_DATA(header));
                    if (ttl > 0 && ttl <= 255) *reply_ttl = static_cast<unsigned>(ttl);
                }
            }
        }
    }
    close(fd);
    return answered;
}

// A TCP refusal is positive evidence of a live host; a timeout is not.
enum class ConnectResult { Timeout, Refused, Open, Error };
ConnectResult connect_to(const Interface& iface, const std::string& ip, unsigned port,
                         int timeout_ms, int* open_fd = nullptr) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return ConnectResult::Error;
    const auto close_if_needed = [&] { if (!open_fd) close(fd); };
    if (!bind_to_interface(fd, iface.name)) { close(fd); return ConnectResult::Error; }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    if (inet_pton(AF_INET, iface.address.c_str(), &local.sin_addr) != 1 ||
        bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        close(fd); return ConnectResult::Error;
    }
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(static_cast<std::uint16_t>(port));
    if (inet_pton(AF_INET, ip.c_str(), &remote.sin_addr) != 1) {
        close(fd); return ConnectResult::Error;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        close(fd); return ConnectResult::Error;
    }
    int error = 0;
    if (connect(fd, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) != 0) {
        error = errno;
        if (error == EINPROGRESS) {
            pollfd pfd{fd, static_cast<short>(POLLOUT | POLLERR), 0};
            const auto ready = poll(&pfd, 1, timeout_ms);
            if (ready > 0) {
                socklen_t length = sizeof(error);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0) error = errno;
            } else error = ready == 0 ? ETIMEDOUT : errno;
        }
    }
    if (!error) {
        if (open_fd) *open_fd = fd;
        close_if_needed();
        return ConnectResult::Open;
    }
    close(fd);
    return error == ECONNREFUSED ? ConnectResult::Refused :
           error == ETIMEDOUT ? ConnectResult::Timeout : ConnectResult::Error;
}

std::string read_banner(int fd, unsigned port) {
    if (port == 80 || port == 8080 || port == 443) {
        // TLS is deliberately not attempted. Plain HTTP may reveal a Server header.
        if (port == 443) return {};
        static constexpr char request[] = "HEAD / HTTP/1.0\r\n\r\n";
        (void)send(fd, request, sizeof(request) - 1, MSG_NOSIGNAL);
    }
    pollfd pfd{fd, POLLIN, 0};
    if (poll(&pfd, 1, 180) <= 0) return {};
    std::array<char, 256> buffer{};
    const auto count = recv(fd, buffer.data(), buffer.size() - 1, 0);
    if (count <= 0) return {};
    std::string text(buffer.data(), static_cast<std::size_t>(count));
    for (auto& ch : text) if (ch == '\r') ch = '\n';
    if (port == 22) {
        const auto end = text.find('\n');
        return text.substr(0, std::min<std::size_t>(end, 90));
    }
    const auto header = text.find("Server:");
    if (header == std::string::npos) return {};
    const auto end = text.find('\n', header);
    return text.substr(header, std::min<std::size_t>(end - header, 90));
}
#endif
} // namespace

unsigned available_discovery_methods() {
    unsigned methods = Arp | Tcp;
#if defined(__linux__) && !USE_DESKTOP
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_ICMP);
    if (fd >= 0) { methods |= Icmp; close(fd); }
#endif
    return methods;
}

std::string discovery_method_names(unsigned methods) {
    std::string result;
    for (const auto& [bit, name] : {std::pair<unsigned, const char*>{Arp, "ARP"},
                                   {Icmp, "ICMP"}, {Tcp, "TCP"}}) {
        if (!(methods & bit)) continue;
        if (!result.empty()) result += ", ";
        result += name;
    }
    return result;
}

std::vector<Interface> interfaces() {
    std::vector<Interface> result;
#if defined(__linux__) && !USE_DESKTOP
    std::set<std::string> routes;
    std::ifstream route("/proc/net/route");
    std::string line;
    std::getline(route, line);
    while (std::getline(route, line)) {
        std::istringstream row(line);
        std::string name, destination;
        if (row >> name >> destination && destination == "00000000") routes.insert(name);
    }
    ifaddrs* root = nullptr;
    if (getifaddrs(&root) != 0) return result;
    for (auto* current = root; current; current = current->ifa_next) {
        if (!current->ifa_addr || !current->ifa_netmask ||
            current->ifa_addr->sa_family != AF_INET ||
            !(current->ifa_flags & IFF_UP) || !(current->ifa_flags & IFF_RUNNING) ||
            (current->ifa_flags & IFF_LOOPBACK) ||
            (current->ifa_flags & IFF_POINTOPOINT)) continue;
        const auto* address = reinterpret_cast<const sockaddr_in*>(current->ifa_addr);
        const auto* mask = reinterpret_cast<const sockaddr_in*>(current->ifa_netmask);
        char ip[INET_ADDRSTRLEN]{}, netmask[INET_ADDRSTRLEN]{};
        if (!inet_ntop(AF_INET, &address->sin_addr, ip, sizeof(ip)) ||
            !inet_ntop(AF_INET, &mask->sin_addr, netmask, sizeof(netmask))) continue;
        result.push_back({current->ifa_name, ip, netmask,
                          routes.count(current->ifa_name) != 0});
    }
    freeifaddrs(root);
    std::stable_sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.default_route && !right.default_route;
    });
#endif
    return result;
}

std::vector<std::string> scan_addresses(const Interface& iface) {
    std::uint32_t local{}, mask{};
    if (!ipv4(iface.address, local) || !ipv4(iface.netmask, mask) || !mask) return {};
    // Keep a broad enterprise subnet scan predictable on this small display/device.
    if (mask < 0xffffff00U) mask = 0xffffff00U;
    const auto network = local & mask;
    const auto broadcast = network | ~mask;
    std::vector<std::string> result;
    for (auto address = network + 1; address < broadcast; ++address)
        if (address != local) result.push_back(address_text(address));
    return result;
}

const char* service_name(unsigned port) {
    switch (port) {
        case 21: return "FTP"; case 22: return "SSH"; case 23: return "Telnet";
        case 25: return "SMTP"; case 53: return "DNS"; case 80: return "HTTP";
        case 110: return "POP3"; case 139: return "NetBIOS"; case 443: return "HTTPS";
        case 445: return "SMB"; case 554: return "RTSP"; case 631: return "IPP";
        case 1883: return "MQTT"; case 3306: return "MySQL"; case 3389: return "RDP";
        case 5432: return "Postgres"; case 5900: return "VNC"; case 8080: return "HTTP-alt";
        case 548: return "AFP"; case 8291: return "WinBox";
        case 8443: return "HTTPS-alt"; case 8728: return "RouterOS API";
        case 9100: return "JetDirect";
        default: return "TCP";
    }
}

std::vector<unsigned> important_ports() {
    return {21, 22, 23, 25, 53, 80, 110, 139, 443, 445, 548, 554, 631, 1883,
            3306, 3389, 5432, 5900, 8080, 8291, 8443, 8728, 9100};
}

std::vector<unsigned> parse_custom_ports(const std::string& text, std::string& error) {
    error.clear();
    std::vector<unsigned> ports;
    if (text.empty()) { error = "Enter one or more TCP ports"; return {}; }
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto end = text.find(',', start);
        const auto last = end == std::string::npos ? text.size() : end;
        auto first = start;
        while (first < last && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
        auto stop = last;
        while (stop > first && std::isspace(static_cast<unsigned char>(text[stop - 1]))) --stop;
        if (first == stop) { error = "Remove empty comma entries"; return {}; }
        unsigned port = 0;
        for (auto i = first; i < stop; ++i) {
            const auto digit = static_cast<unsigned char>(text[i]);
            if (!std::isdigit(digit)) { error = "Use numbers separated by commas"; return {}; }
            port = port * 10 + static_cast<unsigned>(digit - '0');
            if (port > 65535) { error = "Ports must be 1 to 65535"; return {}; }
        }
        if (port == 0) { error = "Ports must be 1 to 65535"; return {}; }
        ports.push_back(port);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    std::sort(ports.begin(), ports.end());
    ports.erase(std::unique(ports.begin(), ports.end()), ports.end());
    return ports;
}

OsFingerprint fingerprint_os(const std::vector<Port>& ports,
                             const std::string& banners, unsigned reply_ttl) {
    // Service/version clues are separate from TCP/IP stack fingerprints. A
    // forwarded port or a service running on another OS can mislead this guess.
    struct Candidate {
        const char* name;
        unsigned score{};
        std::string evidence;
    };
    std::array<Candidate, 7> candidates{{
        {"Windows", 0, {}}, {"macOS / Apple", 0, {}}, {"RouterOS", 0, {}},
        {"Ubuntu", 0, {}}, {"Debian", 0, {}}, {"FreeBSD", 0, {}},
        {"Embedded Unix", 0, {}}
    }};
    const auto add = [&](std::size_t index, unsigned score, const char* reason) {
        auto& item = candidates[index];
        item.score = std::min(95u, item.score + score);
        if (!item.evidence.empty()) item.evidence += "\n";
        item.evidence += reason;
    };
    const auto has = [&](unsigned port) {
        return std::any_of(ports.begin(), ports.end(),
            [port](const auto& item) { return item.number == port; });
    };
    // A single distinctive service earns a tentative guess. Common cross-OS
    // services (SSH, HTTP, printers, etc.) do not identify an OS by port alone.
    if (has(3389)) add(0, 44, "TCP 3389 RDP (can be xrdp)");
    if (has(445)) add(0, 37, "TCP 445 SMB (can be Samba)");
    if (has(3389) && has(445)) candidates[0].score = 68;
    if (has(548)) add(1, 42, "TCP 548 AFP (can be Netatalk)");
    if (has(8291)) add(2, 70, "TCP 8291 WinBox");
    if (has(8728)) add(2, 70, "TCP 8728 RouterOS API");
    if (has(8291) && has(8728)) candidates[2].score = 86;

    std::string lower = banners;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    const auto contains = [&](const char* needle) {
        return lower.find(needle) != std::string::npos;
    };
    if (contains("openssh_for_windows")) add(0, 90, "SSH identifies OpenSSH for Windows");
    if (contains("microsoft-iis")) add(0, 78, "HTTP identifies Microsoft IIS");
    if (contains("ubuntu")) add(3, 86, "Service banner identifies Ubuntu");
    if (contains("debian")) add(4, 84, "Service banner identifies Debian");
    if (contains("freebsd")) add(5, 86, "Service banner identifies FreeBSD");
    if (contains("dropbear")) add(6, 58, "SSH identifies Dropbear (embedded Unix clue)");
    if (contains("darwin") || contains("mac os"))
        add(1, 85, "Service banner identifies Apple OS");

    const auto best = std::max_element(candidates.begin(), candidates.end(),
        [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
    if (best == candidates.end() || !best->score) {
        return {"Inconclusive", 0, reply_ttl ?
            "Reply TTL " + std::to_string(reply_ttl) + " alone cannot identify an OS" :
            "No OS-specific service or banner observed"};
    }
    unsigned score = best->score;
    std::string evidence = best->evidence;
    if (reply_ttl) {
        const bool windows = best->name == std::string("Windows");
        const bool ttl_128 = reply_ttl > 96 && reply_ttl <= 128;
        const bool ttl_64 = reply_ttl > 32 && reply_ttl <= 64;
        if ((windows && ttl_128) || (!windows && ttl_64)) {
            score = std::min(95u, score + 7);
            evidence += "\nReply TTL " + std::to_string(reply_ttl) + " supports guess";
        } else if ((windows && ttl_64) || (!windows && ttl_128)) {
            score = score > 12 ? score - 12 : 1;
            evidence += "\nReply TTL " + std::to_string(reply_ttl) + " conflicts";
        } else evidence += "\nReply TTL " + std::to_string(reply_ttl) + " neutral";
    }
    return {best->name, score, evidence};
}

std::string device_type_from_ports(const std::vector<Port>& ports) {
    const auto has = [&](unsigned number) {
        return std::any_of(ports.begin(), ports.end(),
            [number](const Port& port) { return port.number == number; });
    };
    // These are observed service roles, not an assertion about physical hardware.
    if (has(8291) || has(8728)) return "Network appliance";
    if (has(9100) || has(631)) return "Print device";
    if (has(554)) return "Video device";
    if (has(3389)) return "Remote desktop";
    if (has(445) || has(139)) return "File server";
    if (has(53)) return "DNS device";
    if (has(80) || has(443) || has(8080) || has(8443)) return "Web device";
    if (has(22)) return "SSH device";
    return "Unclassified";
}

static void update_fingerprint(Host& host, const std::string& banners = {}) {
    const auto result = fingerprint_os(host.open_ports, banners, host.observed_ttl);
    host.os_hint = result.name;
    host.os_confidence = result.confidence;
    host.os_evidence = result.evidence;
    host.device_type = device_type_from_ports(host.open_ports);
}

Session::~Session() { stop(); }

void Session::cancel_ports() {
    port_cancel_ = true;
    if (ports_thread_.joinable()) ports_thread_.join();
}

void Session::cancel_service() {
    service_cancel_ = true;
    if (service_thread_.joinable()) service_thread_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    state_.inspecting_service = false;
    ++state_.generation;
}

void Session::cancel_identity() {
    identity_cancel_ = true;
    if (identity_thread_.joinable()) identity_thread_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    state_.inspecting_identity = false;
    ++state_.generation;
}

void Session::stop() {
    cancel_ = true;
    if (discovery_thread_.joinable()) discovery_thread_.join();
    cancel_ports();
    cancel_service();
    cancel_identity();
    std::lock_guard<std::mutex> lock(mutex_);
    state_.scanning = false;
    state_.probing_ports = false;
    state_.probing_ip.clear();
    ++state_.generation;
}

bool Session::inspect_identity(std::string ip) {
    cancel_identity();
    identity_cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (std::none_of(state_.hosts.begin(), state_.hosts.end(),
            [&](const auto& host) { return host.ip == ip; })) return false;
        state_.identity_ip = ip;
        state_.inspecting_identity = true;
        ++state_.generation;
    }
    identity_thread_ = std::thread(&Session::probe_identity, this, std::move(ip));
    return true;
}

void Session::probe_identity(std::string ip) {
    Interface iface;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iface = iface_;
    }
    const auto identity = resolve_host_identity(iface, ip);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!identity_cancel_ && state_.identity_ip == ip) {
        const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
            [&](const auto& host) { return host.ip == ip; });
        if (found != state_.hosts.end()) {
            found->dns_ptr = identity.dns_ptr;
            found->mdns_ptr = identity.mdns_ptr;
            found->advertised_services = identity.advertised_services;
            found->identity_checked = true;
        }
        state_.inspecting_identity = false;
        ++state_.generation;
    }
}

bool Session::inspect_service(std::string ip, unsigned port) {
    if (!port || port > 65535) return false;
    cancel_service();
    service_cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
            [&](const auto& host) { return host.ip == ip; });
        if (found == state_.hosts.end() ||
            std::none_of(found->open_ports.begin(), found->open_ports.end(),
                [port](const auto& item) { return item.number == port; })) return false;
        state_.inspecting_service = true;
        state_.inspecting_ip = ip;
        state_.inspecting_port = port;
        state_.service_lines = {"Checking observed TCP service..."};
        ++state_.generation;
    }
    service_thread_ = std::thread(&Session::probe_service, this, std::move(ip), port);
    return true;
}

void Session::probe_service(std::string ip, unsigned port) {
    Interface iface;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iface = iface_;
    }
    std::vector<std::string> lines;
#if defined(__linux__) && !USE_DESKTOP
    int fd = -1;
    if (connect_to(iface, ip, port, 500, &fd) != ConnectResult::Open)
        lines = {"Port no longer answers", "Run a fresh port probe"};
    else {
        lines = inspect_connected_service(fd, ip, port).lines;
        close(fd);
    }
#else
    (void)port;
    lines = {"Service inspection unavailable in simulator"};
#endif
    std::lock_guard<std::mutex> lock(mutex_);
    if (!service_cancel_ && state_.inspecting_ip == ip && state_.inspecting_port == port) {
        state_.service_lines = std::move(lines);
        state_.inspecting_service = false;
        ++state_.generation;
    }
}

void Session::start(Interface iface, unsigned methods) {
    stop();
    cancel_ = false;
    methods &= available_discovery_methods();
    bool bound = true;
#if defined(__linux__) && !USE_DESKTOP
    bound = false;
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) { bound = bind_to_interface(fd, iface.name); close(fd); }
#endif
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iface_ = iface;
        state_ = {};
        state_.total = static_cast<unsigned>(scan_addresses(iface).size());
        state_.scanning = state_.total != 0 && methods != 0 && bound;
        state_.status = !methods ? "Select at least one available method" :
                        !bound ? "Cannot use selected interface for probes" :
                        state_.scanning ? "Probing " + iface.name + " / " + iface.address :
                                          "No usable IPv4 subnet";
        ++state_.generation;
    }
    if (state_.scanning) discovery_thread_ = std::thread(&Session::discover, this, std::move(iface), methods);
}

bool Session::start_services(Interface iface, std::vector<unsigned> ports, std::string scope) {
    if (ports.empty() || ports.size() > 65535 ||
        std::any_of(ports.begin(), ports.end(), [](unsigned p) { return p == 0 || p > 65535; })) return false;
    std::sort(ports.begin(), ports.end());
    ports.erase(std::unique(ports.begin(), ports.end()), ports.end());
    const auto addresses = scan_addresses(iface);
    if (addresses.empty()) return false;
    stop();
    cancel_ = false;
    bool bound = true;
#if defined(__linux__) && !USE_DESKTOP
    bound = false;
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) { bound = bind_to_interface(fd, iface.name); close(fd); }
#endif
    if (!bound) return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iface_ = iface;
        state_ = {};
        state_.service_scan = true;
        state_.scanning = true;
        state_.status = "Searching " + iface.name + " / " + iface.address;
        state_.total = static_cast<unsigned>(addresses.size());
        state_.port_scope = std::move(scope);
        state_.port_total = static_cast<unsigned>(addresses.size() * ports.size());
        ++state_.generation;
    }
    discovery_thread_ = std::thread(&Session::discover_services, this, std::move(iface), std::move(ports));
    return true;
}

Snapshot Session::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}
bool Session::observe_passive(const Interface& iface, const std::string& ip,
                              const std::string& mac, const std::string& protocol) {
    std::uint32_t address{};
    if (!ipv4(ip, address) || !address || address == 0xffffffff ||
        mac.size() != 17 || iface.name.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (iface_.name != iface.name || iface_.address != iface.address) {
        if (state_.scanning || state_.probing_ports) return false;
        state_ = {};
        iface_ = iface;
    }
    auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
        [&](const Host& host) { return host.ip == ip; });
    bool changed = false;
    if (found == state_.hosts.end()) {
        if (state_.hosts.size() >= 254) return false;
        Host host;
        host.ip = ip;
        host.mac = mac;
        host.discovery = "Passive " + protocol;
        state_.hosts.push_back(std::move(host));
        changed = true;
        std::sort(state_.hosts.begin(), state_.hosts.end(), [](const Host& left, const Host& right) {
            std::uint32_t a{}, b{};
            ipv4(left.ip, a); ipv4(right.ip, b);
            return a < b;
        });
    } else {
        if (found->mac.empty()) { found->mac = mac; changed = true; }
        const auto evidence = "Passive " + protocol;
        if (found->discovery.find(evidence) == std::string::npos) {
            found->discovery += ", " + evidence;
            changed = true;
        }
    }
    if (!changed) return false;
    state_.status = "Passive LAN observations";
    ++state_.generation;
    return true;
}

void Session::discover(Interface iface, unsigned methods) {
#if defined(__linux__) && !USE_DESKTOP
    const auto addresses = scan_addresses(iface);
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> workers;
    for (unsigned worker = 0; worker < 8; ++worker) workers.emplace_back([&, this] {
        while (!cancel_) {
            const auto index = next.fetch_add(1);
            if (index >= addresses.size()) break;
            const auto& ip = addresses[index];
            const auto publish = [&](unsigned method, unsigned reply_ttl = 0) {
                const auto mac = arp_mac(ip, iface.name);
                std::lock_guard<std::mutex> lock(mutex_);
                auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                    [&](const auto& host) { return host.ip == ip; });
                if (found == state_.hosts.end()) {
                    Host host;
                    host.ip = ip;
                    host.mac = mac;
                    host.discovery = discovery_method_names(method);
                    state_.hosts.push_back(std::move(host));
                    std::sort(state_.hosts.begin(), state_.hosts.end(), [](const auto& a, const auto& b) {
                        std::uint32_t first{}, second{};
                        ipv4(a.ip, first); ipv4(b.ip, second); return first < second;
                    });
                } else {
                    if (found->mac.empty()) found->mac = mac;
                    found->discovery += ", " + discovery_method_names(method);
                }
                if (reply_ttl) {
                    const auto host = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                        [&](const auto& item) { return item.ip == ip; });
                    host->observed_ttl = reply_ttl;
                    update_fingerprint(*host);
                }
                ++state_.generation;
            };
            if (!cancel_ && (methods & Arp) && arp_probe(iface, ip, cancel_)) publish(Arp);
            if (!cancel_ && (methods & Icmp)) {
                unsigned reply_ttl = 0;
                if (icmp_probe(iface, ip, static_cast<std::uint16_t>(index + 1), &reply_ttl))
                    publish(Icmp, reply_ttl);
            }
            if (!cancel_ && (methods & Tcp)) {
                for (const auto port : {80u, 443u, 22u, 445u}) {
                    if (cancel_) break;
                    const auto result = connect_to(iface, ip, port, 110);
                    if (result == ConnectResult::Open || result == ConnectResult::Refused) {
                        publish(Tcp); break;
                    }
                }
            }
            std::lock_guard<std::mutex> lock(mutex_);
            ++state_.tested;
            ++state_.generation;
        }
    });
    for (auto& worker : workers) worker.join();
    std::lock_guard<std::mutex> lock(mutex_);
    state_.scanning = false;
    state_.status = cancel_ ? "Scan stopped" : "Scan complete";
    ++state_.generation;
#else
    (void)iface; (void)methods;
    std::lock_guard<std::mutex> lock(mutex_);
    state_.scanning = false;
    state_.status = "LAN scan unavailable in simulator";
    ++state_.generation;
#endif
}

void Session::discover_services(Interface iface, std::vector<unsigned> ports) {
#if defined(__linux__) && !USE_DESKTOP
    const auto addresses = scan_addresses(iface);
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> workers;
    for (unsigned worker = 0; worker < 8; ++worker) workers.emplace_back([&, this] {
        while (!cancel_) {
            const auto index = next.fetch_add(1);
            if (index >= addresses.size()) break;
            const auto& ip = addresses[index];
            unsigned checked = 0;
            unsigned refused = 0, no_response = 0, errors = 0;
            bool found_open = false;
            std::string banners;
            for (const auto port : ports) {
                if (cancel_) break;
                int fd = -1;
                const auto result = connect_to(iface, ip, port, 140, &fd);
                std::string banner;
                if (result == ConnectResult::Open) {
                    found_open = true;
                    if (port == 22 || port == 80 || port == 8080) banner = read_banner(fd, port);
                    close(fd);
                } else if (result == ConnectResult::Refused) ++refused;
                else if (result == ConnectResult::Timeout) ++no_response;
                else ++errors;
                ++checked;
                std::lock_guard<std::mutex> lock(mutex_);
                if (cancel_) break;
                ++state_.port_checked;
                if (result == ConnectResult::Open) {
                    auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                        [&](const auto& host) { return host.ip == ip; });
                    if (found == state_.hosts.end()) {
                        Host host;
                        host.ip = ip;
                        host.mac = arp_mac(ip, iface.name);
                        host.discovery = "TCP service response";
                        host.ports_total = static_cast<unsigned>(ports.size());
                        host.ports_interface = iface.name;
                        host.ports_observed_at = local_timestamp();
                        state_.hosts.push_back(std::move(host));
                        std::sort(state_.hosts.begin(), state_.hosts.end(), [](const Host& a, const Host& b) {
                            std::uint32_t first{}, second{};
                            ipv4(a.ip, first); ipv4(b.ip, second); return first < second;
                        });
                        found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                            [&](const auto& host) { return host.ip == ip; });
                    }
                    found->open_ports.push_back({port, service_name(port)});
                    found->ports_checked = checked;
                    found->ports_refused = refused;
                    found->ports_no_response = no_response;
                    found->ports_errors = errors;
                    std::sort(found->open_ports.begin(), found->open_ports.end(),
                        [](const Port& a, const Port& b) { return a.number < b.number; });
                    if (!banner.empty()) {
                        if (!banners.empty()) banners += "\n";
                        banners += banner;
                    }
                    update_fingerprint(*found, banners);
                } else {
                    const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                        [&](const auto& host) { return host.ip == ip; });
                    if (found != state_.hosts.end()) {
                        found->ports_checked = checked;
                        found->ports_refused = refused;
                        found->ports_no_response = no_response;
                        found->ports_errors = errors;
                    }
                }
                if (result == ConnectResult::Open || state_.port_checked % 16 == 0)
                    ++state_.generation;
            }
            unsigned reply_ttl = 0;
            if (!cancel_ && found_open && icmp_probe(iface, ip,
                    static_cast<std::uint16_t>(index + 1), &reply_ttl)) {
                std::lock_guard<std::mutex> lock(mutex_);
                const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                    [&](const auto& host) { return host.ip == ip; });
                if (found != state_.hosts.end()) {
                    found->observed_ttl = reply_ttl;
                    update_fingerprint(*found, banners);
                    ++state_.generation;
                }
            }
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                [&](const auto& host) { return host.ip == ip; });
            if (found != state_.hosts.end()) {
                found->ports_checked = checked;
                found->ports_refused = refused;
                found->ports_no_response = no_response;
                found->ports_errors = errors;
                found->ports_scanned = !cancel_ && checked == ports.size();
                update_fingerprint(*found, banners);
            }
            if (!cancel_) ++state_.tested;
            ++state_.generation;
        }
    });
    for (auto& worker : workers) worker.join();
    std::lock_guard<std::mutex> lock(mutex_);
    state_.scanning = false;
    state_.status = cancel_ ? "Search stopped" : "Search complete";
    ++state_.generation;
#else
    (void)iface; (void)ports;
    std::lock_guard<std::mutex> lock(mutex_);
    state_.scanning = false;
    state_.status = "LAN search unavailable in simulator";
    ++state_.generation;
#endif
}

bool Session::inspect(std::string ip, std::vector<unsigned> ports, std::string scope) {
    if (ports.empty() || ports.size() > 65535 ||
        std::any_of(ports.begin(), ports.end(), [](unsigned port) { return port == 0 || port > 65535; }))
        return false;
    std::sort(ports.begin(), ports.end());
    ports.erase(std::unique(ports.begin(), ports.end()), ports.end());
    cancel_ports();
    port_cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
            [&](const auto& host) { return host.ip == ip; });
        if (found == state_.hosts.end()) return false;
        found->open_ports.clear();
        found->ports_scanned = false;
        found->ports_checked = 0;
        found->ports_refused = 0;
        found->ports_no_response = 0;
        found->ports_errors = 0;
        found->ports_total = static_cast<unsigned>(ports.size());
        found->ports_interface = iface_.name;
        found->ports_observed_at = local_timestamp();
        found->ports_scope = scope;
        found->os_hint = "Inconclusive";
        found->os_evidence = "Port scan in progress";
        found->os_confidence = 0;
        found->observed_ttl = 0;
        state_.probing_ports = true;
        state_.probing_ip = ip;
        state_.port_scope = std::move(scope);
        state_.port_checked = 0;
        state_.port_total = static_cast<unsigned>(ports.size());
        ++state_.generation;
    }
    ports_thread_ = std::thread(&Session::probe_ports, this, std::move(ip), std::move(ports));
    return true;
}

void Session::probe_ports(std::string ip, std::vector<unsigned> ports) {
#if defined(__linux__) && !USE_DESKTOP
    Interface iface;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iface = iface_;
    }
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> workers;
    std::string banners;
    // A small fan-out avoids dropping answers from consumer routers that rate-limit
    // bursts of simultaneous SYNs, while keeping a full-range probe responsive.
    const auto worker_count = std::min<std::size_t>(8, ports.size());
    for (std::size_t i = 0; i < worker_count; ++i) workers.emplace_back([&, this] {
        while (!cancel_ && !port_cancel_) {
            const auto index = next.fetch_add(1);
            if (index >= ports.size()) break;
            const auto port = ports[index];
            int fd = -1;
            const auto result = iface.address.empty() ? ConnectResult::Error :
                connect_to(iface, ip, port, 120, &fd);
            const bool open = result == ConnectResult::Open;
            std::string candidate;
            if (open) {
                if (port == 22 || port == 80 || port == 8080) candidate = read_banner(fd, port);
                close(fd);
            }
            std::lock_guard<std::mutex> lock(mutex_);
            if (cancel_ || port_cancel_) break;
            const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
                [&](const auto& host) { return host.ip == ip; });
            if (found == state_.hosts.end()) break;
            ++state_.port_checked;
            ++found->ports_checked;
            if (result == ConnectResult::Refused) ++found->ports_refused;
            else if (result == ConnectResult::Timeout) ++found->ports_no_response;
            else if (result == ConnectResult::Error) ++found->ports_errors;
            if (open) {
                found->open_ports.push_back({port, service_name(port)});
                std::sort(found->open_ports.begin(), found->open_ports.end(),
                    [](const Port& a, const Port& b) { return a.number < b.number; });
                if (!candidate.empty()) {
                    if (!banners.empty()) banners += "\n";
                    banners += candidate;
                }
                update_fingerprint(*found, banners);
            }
            if (open || state_.port_checked % 16 == 0 || state_.port_checked == state_.port_total)
                ++state_.generation;
        }
    });
    for (auto& worker : workers) worker.join();
    unsigned reply_ttl = 0;
    if (!cancel_ && !port_cancel_)
        (void)icmp_probe(iface, ip, 1, &reply_ttl);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(state_.hosts.begin(), state_.hosts.end(),
            [&](const auto& host) { return host.ip == ip; });
        if (found != state_.hosts.end()) {
            found->ports_scanned = !cancel_ && !port_cancel_ && found->ports_checked == found->ports_total;
            found->observed_ttl = reply_ttl;
            update_fingerprint(*found, banners);
            if (!found->ports_scanned) found->os_evidence += "\nPort scan incomplete";
        }
    }
#else
    (void)ip; (void)ports;
#endif
    std::lock_guard<std::mutex> lock(mutex_);
    state_.probing_ports = false;
    state_.probing_ip.clear();
    ++state_.generation;
}

} // namespace platform::lan
