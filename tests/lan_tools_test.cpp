// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_tools.h"
#include <cassert>
#include <cstdint>
#include <vector>

int main() {
    using namespace platform::lantools;
    std::vector<std::uint8_t> dns{0x12, 0x34, 0x81, 0x85, 0, 1, 0, 0, 0, 0, 0, 0};
    assert(valid_dns_reply(dns, 0x1234)); // A refused query still proves a DNS responder.
    assert(!valid_dns_reply(dns, 0x1235));
    dns[2] = 0x01;
    assert(!valid_dns_reply(dns, 0x1234)); // A query is not a service reply.

    std::vector<std::uint8_t> ntp_request(48), ntp_reply(48);
    ntp_request[0] = 0x23;
    for (unsigned i = 0; i < 8; ++i) ntp_request[40 + i] = static_cast<std::uint8_t>(i + 10);
    ntp_reply[0] = 0x24;
    for (unsigned i = 0; i < 8; ++i) ntp_reply[24 + i] = ntp_request[40 + i];
    assert(valid_ntp_reply(ntp_reply, ntp_request));
    ntp_reply[27] ^= 1;
    assert(!valid_ntp_reply(ntp_reply, ntp_request));

    std::vector<std::uint8_t> coap_request{0x42, 0x01, 0x33, 0x44, 0xab, 0xcd};
    std::vector<std::uint8_t> coap_reply{0x62, 0x45, 0x33, 0x44, 0xab, 0xcd};
    assert(valid_coap_reply(coap_reply, coap_request));
    coap_reply[5] ^= 1;
    assert(!valid_coap_reply(coap_reply, coap_request));
    return 0;
}
