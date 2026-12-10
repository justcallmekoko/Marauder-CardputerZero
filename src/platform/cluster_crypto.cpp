// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_crypto.h"

#include <openssl/evp.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <memory>

namespace platform::cluster {
namespace {
constexpr std::size_t RadiotapLength = 12;
constexpr std::size_t HeaderLength = 24;
constexpr std::size_t CcmpHeaderLength = 8;
constexpr std::size_t MicLength = 8;
constexpr std::size_t AadLength = 22;
using Context = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

std::array<uint8_t, AadLength> aad_for(const uint8_t* frame) {
    std::array<uint8_t, AadLength> aad{};
    aad[0] = frame[0];
    aad[1] = static_cast<uint8_t>((frame[1] & ~0x38u) | 0x40u);
    std::copy_n(frame + 4, 18, aad.begin() + 2);
    aad[20] = frame[22] & 0x0fu;
    return aad;
}

std::array<uint8_t, 13> nonce_for(const uint8_t* frame, const uint8_t* ccmp) {
    std::array<uint8_t, 13> nonce{};
    std::copy_n(frame + 10, 6, nonce.begin() + 1);
    nonce[7] = ccmp[7]; nonce[8] = ccmp[6]; nonce[9] = ccmp[5];
    nonce[10] = ccmp[4]; nonce[11] = ccmp[1]; nonce[12] = ccmp[0];
    return nonce;
}

bool seal(const Lmk& key, const uint8_t* nonce, const uint8_t* aad,
          const uint8_t* plain, std::size_t size, uint8_t* crypt, uint8_t* tag) {
    if (size > INT_MAX) return false;
    Context ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!ctx || EVP_EncryptInit_ex(ctx.get(), EVP_aes_128_ccm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_CCM_SET_IVLEN, 13, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_CCM_SET_TAG, MicLength, nullptr) != 1 ||
        EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), nonce) != 1) return false;
    int count = 0;
    return EVP_EncryptUpdate(ctx.get(), nullptr, &count, nullptr, static_cast<int>(size)) == 1 &&
           EVP_EncryptUpdate(ctx.get(), nullptr, &count, aad, AadLength) == 1 &&
           EVP_EncryptUpdate(ctx.get(), crypt, &count, plain, static_cast<int>(size)) == 1 &&
           count == static_cast<int>(size) &&
           EVP_EncryptFinal_ex(ctx.get(), crypt + size, &count) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_CCM_GET_TAG, MicLength, tag) == 1;
}

bool open(const Lmk& key, const uint8_t* nonce, const uint8_t* aad,
          const uint8_t* crypt, std::size_t size, const uint8_t* tag, uint8_t* plain) {
    if (size > INT_MAX) return false;
    Context ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::array<uint8_t, MicLength> supplied_tag{};
    std::copy_n(tag, MicLength, supplied_tag.begin());
    if (!ctx || EVP_DecryptInit_ex(ctx.get(), EVP_aes_128_ccm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_CCM_SET_IVLEN, 13, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_CCM_SET_TAG, MicLength,
                            supplied_tag.data()) != 1 ||
        EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), nonce) != 1) return false;
    int count = 0;
    return EVP_DecryptUpdate(ctx.get(), nullptr, &count, nullptr, static_cast<int>(size)) == 1 &&
           EVP_DecryptUpdate(ctx.get(), nullptr, &count, aad, AadLength) == 1 &&
           EVP_DecryptUpdate(ctx.get(), plain, &count, crypt, static_cast<int>(size)) == 1 &&
           count == static_cast<int>(size);
}
} // namespace

bool derive_lmk(const std::string& shared_key, Lmk& lmk) {
    const std::string material = shared_key + "_lmk";
    std::array<uint8_t, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(material.data(), material.size(), digest.data(), &size,
                   EVP_sha256(), nullptr) != 1 || size < lmk.size()) return false;
    std::copy_n(digest.begin(), lmk.size(), lmk.begin());
    return true;
}

std::vector<uint8_t> make_secure_air_frame(const Mac& source, const Mac& destination,
                                           const uint8_t* payload, std::size_t length,
                                           uint16_t sequence, uint32_t random_value,
                                           uint64_t packet_number, const Lmk& lmk) {
    if (packet_number == 0 || packet_number >= (uint64_t{1} << 48)) return {};
    const auto plain = make_air_frame(source, destination, payload, length, sequence, random_value);
    if (plain.empty()) return {};
    const auto body_length = plain.size() - RadiotapLength - HeaderLength;
    std::vector<uint8_t> result(plain.size() + CcmpHeaderLength + MicLength);
    std::copy_n(plain.begin(), RadiotapLength + HeaderLength, result.begin());
    auto* frame = result.data() + RadiotapLength;
    frame[1] |= 0x40;
    auto* ccmp = frame + HeaderLength;
    ccmp[0] = static_cast<uint8_t>(packet_number);
    ccmp[1] = static_cast<uint8_t>(packet_number >> 8);
    ccmp[2] = 0;
    ccmp[3] = 0x20;
    for (unsigned i = 2; i < 6; ++i)
        ccmp[i + 2] = static_cast<uint8_t>(packet_number >> (i * 8));
    const auto nonce = nonce_for(frame, ccmp);
    const auto aad = aad_for(frame);
    if (!seal(lmk, nonce.data(), aad.data(), plain.data() + RadiotapLength + HeaderLength,
              body_length, ccmp + CcmpHeaderLength, ccmp + CcmpHeaderLength + body_length)) return {};
    return result;
}

bool decrypt_secure_action(const uint8_t* frame, std::size_t length,
                           const Lmk& lmk, std::vector<uint8_t>& plaintext_body) {
    plaintext_body.clear();
    if (!frame || length < HeaderLength + CcmpHeaderLength + MicLength + 15 ||
        frame[0] != 0xd0 || (frame[1] & 0x43) != 0x40) return false;
    const auto* ccmp = frame + HeaderLength;
    if (ccmp[2] != 0 || ccmp[3] != 0x20) return false;
    const auto size = length - HeaderLength - CcmpHeaderLength - MicLength;
    std::vector<uint8_t> plain(size);
    const auto nonce = nonce_for(frame, ccmp);
    const auto aad = aad_for(frame);
    if (!open(lmk, nonce.data(), aad.data(), ccmp + CcmpHeaderLength,
              size, ccmp + CcmpHeaderLength + size, plain.data())) return false;
    if (plain[0] != 0x7f || std::memcmp(plain.data() + 1, "\x18\xfe\x34", 3) != 0 ||
        plain[8] != 0xdd || plain[9] < 5 || size < 10u + plain[9] ||
        std::memcmp(plain.data() + 10, "\x18\xfe\x34", 3) != 0 ||
        plain[13] != 4 || ((plain[14] & 0x0f) != 1 &&
                           ((plain[14] & 0x0f) != 2 || (plain[14] & 0x10)))) return false;
    plaintext_body = std::move(plain);
    return true;
}
} // namespace platform::cluster
