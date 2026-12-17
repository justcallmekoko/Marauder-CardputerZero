// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_recon.h"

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
    if (platform::lan::os_hint_from_ports({Port{3389, "RDP"}, Port{445, "SMB"}}) !=
        "Windows-like services") return 5;
    if (platform::lan::os_hint_from_ports({Port{22, "SSH"}}) != "Inconclusive") return 6;
    if (platform::lan::os_hint_from_ports({Port{80, "HTTP"}}) != "Inconclusive") return 7;
    if (std::string(platform::lan::service_name(443)) != "HTTPS") return 8;
    if (platform::lan::os_hint_from_banner("SSH-2.0-OpenSSH_9.2p1 Debian-2") !=
        "Debian-like banner") return 9;
    if (platform::lan::discovery_method_names(platform::lan::Arp | platform::lan::Tcp) !=
        "ARP, TCP") return 10;
    if (!platform::lan::discovery_method_names(0).empty()) return 11;
    if (platform::lan::important_ports().size() != 20 ||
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
#endif
    return 0;
}
