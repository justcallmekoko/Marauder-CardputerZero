// SPDX-License-Identifier: AGPL-3.0-only
#include "lan_service_probe.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <openssl/bio.h>
#include <openssl/buffer.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#if defined(__linux__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace platform::lan {
namespace {

std::string clean(std::string text, std::size_t limit = 100) {
    if (text.size() > limit) text.resize(limit);
    for (char& ch : text)
        if (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126)
            ch = ' ';
    return text;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::string header_value(const std::string& response, const std::string& name) {
    const auto lowered = lower(response);
    const auto start = lowered.find("\n" + lower(name) + ":");
    if (start == std::string::npos) return {};
    const auto value_start = start + name.size() + 2;
    const auto end = response.find('\n', value_start);
    auto value = response.substr(value_start, end == std::string::npos ? 100 : end - value_start);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
    return clean(value);
}

#if defined(__linux__)
void set_timeout(int fd) {
    const timeval timeout{1, 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    const auto flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
}

std::string receive_text(int fd, std::size_t limit = 8192) {
    std::string response;
    std::array<char, 1024> buffer{};
    while (response.size() < limit) {
        const auto count = recv(fd, buffer.data(), std::min(buffer.size(), limit - response.size()), 0);
        if (count <= 0) break;
        response.append(buffer.data(), static_cast<std::size_t>(count));
        if (response.find("</title>") != std::string::npos ||
            response.find("</TITLE>") != std::string::npos) break;
    }
    return response;
}

std::string name_part(X509_NAME* name, int field) {
    if (!name) return {};
    std::array<char, 192> buffer{};
    const auto count = X509_NAME_get_text_by_NID(name, field, buffer.data(),
                                                  static_cast<int>(buffer.size()));
    return count > 0 ? clean(std::string(buffer.data(), static_cast<std::size_t>(count))) : "";
}

std::string certificate_expiry(const ASN1_TIME* time) {
    if (!time) return {};
    std::unique_ptr<BIO, decltype(&BIO_free)> output(BIO_new(BIO_s_mem()), BIO_free);
    if (!output || ASN1_TIME_print(output.get(), time) != 1) return {};
    BUF_MEM* memory = nullptr;
    BIO_get_mem_ptr(output.get(), &memory);
    return memory && memory->data ? clean(std::string(memory->data, memory->length)) : "";
}

std::string ssh_key(const std::string& ip, unsigned port) {
    in_addr address{};
    if (inet_pton(AF_INET, ip.c_str(), &address) != 1 || port == 0 || port > 65535) return {};
    char canonical[INET_ADDRSTRLEN]{};
    if (!inet_ntop(AF_INET, &address, canonical, sizeof(canonical))) return {};
    const auto command = std::string("/usr/bin/ssh-keyscan -T 2 -p ") +
        std::to_string(port) + " " + canonical + " 2>/dev/null";
    std::unique_ptr<FILE, decltype(&pclose)> pipe(popen(command.c_str(), "r"), pclose);
    if (!pipe) return {};
    std::array<char, 4096> buffer{};
    std::string fallback;
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get())) {
        const auto fingerprint = ssh_key_fingerprint(buffer.data());
        if (fingerprint.empty()) continue;
        if (std::string(buffer.data()).find("ssh-ed25519") != std::string::npos)
            return fingerprint;
        if (fallback.empty()) fallback = fingerprint;
    }
    return fallback;
}

std::string smb_dialect(int fd) {
    std::array<unsigned char, 112> request{};
    request[3] = 108;
    request[4] = 0xfe; request[5] = 'S'; request[6] = 'M'; request[7] = 'B';
    request[8] = 64; request[18] = 1; // SMB2 header, one credit.
    request[68] = 36; request[70] = 4; request[72] = 1;
    const std::array<unsigned, 4> dialects{0x0202, 0x0210, 0x0300, 0x0302};
    for (std::size_t index = 0; index < dialects.size(); ++index) {
        request[104 + index * 2] = static_cast<unsigned char>(dialects[index]);
        request[105 + index * 2] = static_cast<unsigned char>(dialects[index] >> 8);
    }
    if (send(fd, request.data(), request.size(), MSG_NOSIGNAL) !=
        static_cast<ssize_t>(request.size())) return {};
    std::array<unsigned char, 160> response{};
    const auto size = recv(fd, response.data(), response.size(), MSG_WAITALL);
    if (size < 74 || response[4] != 0xfe || response[5] != 'S' ||
        response[6] != 'M' || response[7] != 'B' ||
        response[12] != 0 || response[13] != 0 ||
        response[14] != 0 || response[15] != 0 || response[16] != 0) return {};
    const auto dialect = static_cast<unsigned>(response[72]) |
                         (static_cast<unsigned>(response[73]) << 8);
    switch (dialect) {
        case 0x0202: return "SMB 2.0.2";
        case 0x0210: return "SMB 2.1";
        case 0x0300: return "SMB 3.0";
        case 0x0302: return "SMB 3.0.2";
        case 0x0311: return "SMB 3.1.1";
        default: return "SMB2 response";
    }
}
#endif

} // namespace

ServiceInspection inspect_http_text(const std::string& response) {
    ServiceInspection result;
    const auto end = response.find('\n');
    if (response.rfind("HTTP/", 0) != 0) {
        result.lines.push_back("HTTP response not confirmed");
        return result;
    }
    result.lines.push_back(clean(response.substr(0, end)));
    const auto server = header_value(response, "Server");
    if (!server.empty()) result.lines.push_back("Server: " + server);
    const auto type = header_value(response, "Content-Type");
    if (!type.empty()) result.lines.push_back("Type: " + type);
    const auto lowered = lower(response);
    const auto title = lowered.find("<title");
    if (title != std::string::npos) {
        const auto opening = response.find('>', title);
        const auto closing = lowered.find("</title>", opening == std::string::npos ? title : opening);
        if (opening != std::string::npos && closing != std::string::npos && closing > opening + 1)
            result.lines.push_back("Title: " + clean(response.substr(opening + 1, closing - opening - 1), 75));
    }
    return result;
}

std::string ssh_key_fingerprint(const std::string& keyscan_line) {
    const auto type_start = keyscan_line.find(" ssh-");
    if (type_start == std::string::npos) return {};
    const auto type_end = keyscan_line.find(' ', type_start + 1);
    if (type_end == std::string::npos) return {};
    const auto data_end = keyscan_line.find_first_of(" \r\n", type_end + 1);
    const auto base64 = keyscan_line.substr(type_end + 1, data_end - type_end - 1);
    if (base64.empty() || base64.size() > 4096 || base64.size() % 4 != 0) return {};
    std::vector<unsigned char> decoded(base64.size());
    auto length = EVP_DecodeBlock(decoded.data(),
        reinterpret_cast<const unsigned char*>(base64.data()), static_cast<int>(base64.size()));
    if (length <= 0) return {};
    for (auto index = base64.size(); index && base64[index - 1] == '='; --index) --length;
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned digest_length = 0;
    if (EVP_Digest(decoded.data(), static_cast<std::size_t>(length), digest.data(),
                   &digest_length, EVP_sha256(), nullptr) != 1) return {};
    std::array<unsigned char, 128> encoded{};
    EVP_EncodeBlock(encoded.data(), digest.data(), static_cast<int>(digest_length));
    std::string fingerprint(reinterpret_cast<const char*>(encoded.data()));
    while (!fingerprint.empty() && fingerprint.back() == '=') fingerprint.pop_back();
    return clean(keyscan_line.substr(type_start + 1, type_end - type_start - 1), 20) +
           " SHA256:" + fingerprint;
}

ServiceInspection inspect_connected_service(int fd, const std::string& ip, unsigned port) {
    ServiceInspection result;
#if defined(__linux__)
    set_timeout(fd);
    if (port >= 9100 && port <= 9107) {
        result.lines.push_back("Printer data port: connect only");
        result.lines.push_back("No service payload sent");
        return result;
    }
    if (port == 22) {
        const auto banner = clean(receive_text(fd, 256), 120);
        result.lines.push_back(banner.rfind("SSH-", 0) == 0 ? "SSH confirmed" : "SSH not confirmed");
        if (!banner.empty()) result.lines.push_back("Banner: " + banner);
        const auto key = ssh_key(ip, port);
        if (!key.empty()) {
            const auto hash = key.find(" SHA256:");
            if (hash == std::string::npos) result.lines.push_back("Host key: " + key);
            else {
                result.lines.push_back("Host key: " + key.substr(0, hash));
                const auto fingerprint = key.substr(hash + 8);
                result.lines.push_back("SHA256: " + fingerprint.substr(0, 28));
                if (fingerprint.size() > 28)
                    result.lines.push_back("        " + fingerprint.substr(28));
            }
        }
        return result;
    }
    if (port == 445) {
        const auto dialect = smb_dialect(fd);
        result.lines.push_back(dialect.empty() ? "SMB not confirmed" : dialect);
        return result;
    }
    if (port == 80 || port == 8080) {
        const auto request = std::string("GET / HTTP/1.0\r\nHost: ") + ip +
            (port == 80 ? "" : ":" + std::to_string(port)) +
            "\r\nConnection: close\r\n\r\n";
        (void)send(fd, request.data(), request.size(), MSG_NOSIGNAL);
        return inspect_http_text(receive_text(fd));
    }
    if (port == 443 || port == 8443) {
        std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
        if (!context) { result.lines.push_back("TLS setup failed"); return result; }
        SSL_CTX_set_verify(context.get(), SSL_VERIFY_NONE, nullptr);
        std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(context.get()), SSL_free);
        if (!ssl || SSL_set_fd(ssl.get(), fd) != 1 || SSL_connect(ssl.get()) != 1) {
            result.lines.push_back("TLS handshake not confirmed"); return result;
        }
        result.lines.push_back(std::string("TLS ") + SSL_get_version(ssl.get()));
        result.lines.push_back(std::string("Cipher: ") + SSL_get_cipher_name(ssl.get()));
        std::unique_ptr<X509, decltype(&X509_free)> certificate(SSL_get1_peer_certificate(ssl.get()), X509_free);
        if (certificate) {
            const auto subject = name_part(X509_get_subject_name(certificate.get()), NID_commonName);
            const auto issuer = name_part(X509_get_issuer_name(certificate.get()), NID_commonName);
            const auto expiry = certificate_expiry(X509_get0_notAfter(certificate.get()));
            if (!subject.empty()) result.lines.push_back("Cert CN: " + subject);
            if (!issuer.empty()) result.lines.push_back("Issuer: " + issuer);
            if (!expiry.empty()) result.lines.push_back("Expires: " + expiry);
        }
        const auto request = std::string("GET / HTTP/1.0\r\nHost: ") + ip +
            (port == 443 ? "" : ":" + std::to_string(port)) +
            "\r\nConnection: close\r\n\r\n";
        (void)SSL_write(ssl.get(), request.data(), static_cast<int>(request.size()));
        std::string response;
        std::array<char, 2048> buffer{};
        for (unsigned read = 0; read < 4; ++read) {
            const auto count = SSL_read(ssl.get(), buffer.data(), static_cast<int>(buffer.size()));
            if (count <= 0) break;
            response.append(buffer.data(), static_cast<std::size_t>(count));
            if (response.find("</title>") != std::string::npos) break;
        }
        if (!response.empty()) {
            const auto http = inspect_http_text(response);
            result.lines.insert(result.lines.end(), http.lines.begin(), http.lines.end());
        }
        return result;
    }
    const auto greeting = clean(receive_text(fd, 512), 100);
    if (greeting.empty()) result.lines.push_back("No safe service response");
    else result.lines.push_back("Greeting: " + greeting);
#else
    (void)fd; (void)ip; (void)port;
    result.lines.push_back("Service inspection unavailable");
#endif
    return result;
}

} // namespace platform::lan
