// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "lan_recon.h"
#include <cstdint>
#include <string>
#include <vector>

namespace platform::lan {

struct HostIdentity {
    std::string dns_ptr;
    std::string mdns_ptr;
    std::vector<std::string> advertised_services;
};

struct DnsPtr { std::string owner, target; };
std::vector<DnsPtr> parse_dns_ptr_answers(const std::uint8_t* data, std::size_t size);
HostIdentity resolve_host_identity(const Interface& iface, const std::string& ip);

} // namespace platform::lan
