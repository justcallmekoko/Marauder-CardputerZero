// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cluster_protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace platform::cluster {

using Lmk = std::array<uint8_t, 16>;

// C5 derives its ESP-NOW LMK from SHA256(shared key + "_lmk"), first 16 bytes.
bool derive_lmk(const std::string& shared_key, Lmk& lmk);

// ESP-NOW protected vendor action frames use CCMP with an eight-byte MIC and
// a zero priority byte in the nonce (unlike ordinary management CCMP). The
// caller owns the packet number and must never reuse it with the same LMK/MAC.
std::vector<uint8_t> make_secure_air_frame(const Mac& source, const Mac& destination,
                                           const uint8_t* payload, std::size_t length,
                                           uint16_t sequence, uint32_t random_value,
                                           uint64_t packet_number, const Lmk& lmk);

// Accepts an 802.11 frame without radiotap/FCS. The MIC must verify before
// the plaintext is returned. A real C5 encrypted capture is still required to
// verify Espressif's hardware CCMP behavior against this software codec.
bool decrypt_secure_action(const uint8_t* dot11, std::size_t length,
                           const Lmk& lmk, std::vector<uint8_t>& plaintext_body);

} // namespace platform::cluster
