// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_names.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

int main() {
    std::vector<std::uint8_t> packet{0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
    const auto add_name = [&](const std::string& name) {
        std::size_t start = 0;
        while (start < name.size()) {
            const auto end = name.find('.', start);
            const auto stop = end == std::string::npos ? name.size() : end;
            packet.push_back(static_cast<std::uint8_t>(stop - start));
            packet.insert(packet.end(), name.begin() + static_cast<std::ptrdiff_t>(start),
                          name.begin() + static_cast<std::ptrdiff_t>(stop));
            start = stop + 1;
        }
        packet.push_back(0);
    };
    add_name("_http._tcp.local");
    packet.insert(packet.end(), {0, 12, 0, 1, 0, 0, 0, 10});
    const auto length_at = packet.size();
    packet.insert(packet.end(), {0, 0});
    const auto target_at = packet.size();
    add_name("Printer._http._tcp.local");
    packet[length_at + 1] = static_cast<std::uint8_t>(packet.size() - target_at);
    const auto records = platform::lan::parse_dns_ptr_answers(packet.data(), packet.size());
    if (records.size() != 1 || records[0].owner != "_http._tcp.local" ||
        records[0].target != "Printer._http._tcp.local") return 1;
    for (std::size_t size = 0; size < packet.size(); ++size)
        (void)platform::lan::parse_dns_ptr_answers(packet.data(), size);
    const std::vector<std::uint8_t> cycle{0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0,
                                           0xc0, 12, 0, 12, 0, 1, 0, 0, 0, 0, 0, 2,
                                           0xc0, 12};
    if (!platform::lan::parse_dns_ptr_answers(cycle.data(), cycle.size()).empty()) return 2;
    return 0;
}
