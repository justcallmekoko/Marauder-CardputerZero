// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_recon.h"
#include "lan_service_probe.h"

#include <algorithm>
#include <string>

int main() {
    using platform::lan::Interface;
    using platform::lan::Port;
    using platform::lan::scan_addresses;
    const auto local = scan_addresses(Interface{"eth0", "192.168.1.140", "255.255.255.0"});
    if (local.size() != 253 || local.front() != "192.168.1.1" ||
        local.back() != "192.168.1.254" ||
        std::find(local.begin(), local.end(), "192.168.1.140") != local.end()) return 1;
    const auto broad = scan_addresses(Interface{"eth0", "10.18.7.42", "255.255.0.0"});
    if (broad.size() != 253 || broad.front() != "10.18.7.1" || broad.back() != "10.18.7.254") return 2;
    const auto narrow = scan_addresses(Interface{"eth0", "172.16.1.1", "255.255.255.252"});
    if (narrow.size() != 1 || narrow.front() != "172.16.1.2") return 3;
    if (!scan_addresses(Interface{"eth0", "bad", "255.255.255.0"}).empty()) return 4;
    const auto single_rdp = platform::lan::fingerprint_os({Port{3389, "RDP"}});
    if (single_rdp.name != "Windows" || single_rdp.confidence < 30 ||
        single_rdp.confidence >= 50) return 5;
    const auto windows_pair = platform::lan::fingerprint_os(
        {Port{3389, "RDP"}, Port{445, "SMB"}}, {}, 128);
    if (windows_pair.name != "Windows" || windows_pair.confidence <= single_rdp.confidence ||
        windows_pair.evidence.find("TTL 128") == std::string::npos) return 6;
    if (platform::lan::fingerprint_os({Port{22, "SSH"}}).name != "Inconclusive" ||
        platform::lan::fingerprint_os({Port{80, "HTTP"}}).confidence != 0) return 7;
    if (std::string(platform::lan::service_name(443)) != "HTTPS") return 8;
    const auto debian = platform::lan::fingerprint_os(
        {Port{22, "SSH"}}, "SSH-2.0-OpenSSH_9.2p1 Debian-2", 64);
    if (debian.name != "Debian" || debian.confidence < 80) return 9;
    const auto conflicting = platform::lan::fingerprint_os(
        {Port{3389, "RDP"}}, {}, 64);
    if (conflicting.name != "Windows" ||
        conflicting.confidence >= single_rdp.confidence) return 18;
    if (platform::lan::fingerprint_os({}, {}, 64).name != "Inconclusive") return 19;
    if (platform::lan::fingerprint_os({Port{8291, "WinBox"}}).name != "RouterOS") return 20;
    if (platform::lan::device_type_from_ports({Port{9100, "JetDirect"}}) != "Print device" ||
        platform::lan::device_type_from_ports({Port{554, "RTSP"}}) != "Video device" ||
        platform::lan::device_type_from_ports({Port{22, "SSH"}}) != "SSH device" ||
        platform::lan::device_type_from_ports({}) != "Unclassified") return 21;
    const auto http = platform::lan::inspect_http_text(
        "HTTP/1.1 200 OK\r\nServer: nginx/1.25\r\nContent-Type: text/html\r\n\r\n"
        "<html><title>Router Admin</title></html>");
    if (http.lines.size() != 4 || http.lines[1] != "Server: nginx/1.25" ||
        http.lines[3] != "Title: Router Admin") return 22;
    if (platform::lan::ssh_key_fingerprint("host ssh-ed25519 AQID\n").find(
            "ssh-ed25519 SHA256:") != 0) return 23;
    if (platform::lan::discovery_method_names(platform::lan::Arp | platform::lan::Tcp) !=
        "ARP, TCP") return 10;
    if (!platform::lan::discovery_method_names(0).empty()) return 11;
    if (platform::lan::important_ports().size() != 23 ||
        platform::lan::important_ports().front() != 21 ||
        platform::lan::important_ports().back() != 9100) return 12;
    std::string error;
    if (platform::lan::parse_custom_ports("443, 22,443, 65535", error) !=
        std::vector<unsigned>({22, 443, 65535}) || !error.empty()) return 13;
    for (const auto& invalid : {"", "0", "65536", "22,", ",22", "22,,80", "22-80", "2x"}) {
        if (!platform::lan::parse_custom_ports(invalid, error).empty() || error.empty()) return 14;
    }
#if USE_DESKTOP
    platform::lan::Session session;
    if (session.start_services(Interface{"eth0", "192.168.1.140", "255.255.255.0"},
                               {80, 443, 80}, "Custom TCP ports") != true) return 15;
    const auto snapshot = session.snapshot();
    if (!snapshot.service_scan || snapshot.total != 253 || snapshot.port_total != 506 ||
        snapshot.port_scope != "Custom TCP ports") return 16;
    session.stop();
    if (session.start_services(Interface{"eth0", "192.168.1.140", "255.255.255.0"},
                                {0}, "Invalid")) return 17;
    platform::lan::Session passive;
    const Interface link{"eth0", "192.168.1.140", "255.255.255.0"};
    if (passive.observe_passive(link, "0.0.0.0", "00:11:22:33:44:55", "DHCP")) return 18;
    if (!passive.observe_passive(link, "192.168.1.50", "00:11:22:33:44:55", "ARP")) return 19;
    if (passive.observe_passive(link, "192.168.1.50", "00:11:22:33:44:55", "ARP")) return 20;
    if (!passive.observe_passive(link, "192.168.1.50", "00:11:22:33:44:55", "mDNS")) return 21;
    const auto seen = passive.snapshot();
    if (seen.hosts.size() != 1 || seen.hosts[0].ip != "192.168.1.50" ||
        seen.hosts[0].discovery.find("Passive ARP") == std::string::npos ||
        seen.hosts[0].discovery.find("Passive mDNS") == std::string::npos) return 22;
#endif
    return 0;
}
