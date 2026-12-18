// SPDX-License-Identifier: AGPL-3.0-only
#include "evidence_files.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <system_error>

namespace platform::evidence {
namespace {
namespace fs = std::filesystem;
constexpr std::uintmax_t max_lan_bytes = 8 * 1024 * 1024;
constexpr std::uintmax_t max_ble_bytes = 64 * 1024 * 1024;
constexpr std::size_t max_hosts = 4096, max_ports = 65535, max_services = 256;
constexpr std::uintmax_t reserve_bytes = 32 * 1024 * 1024;

bool valid_name(Kind kind, const std::string& name) {
    const auto suffix = kind == Kind::Lan ? ".lan" : ".ble.jsonl";
    return name.size() > 10 && name.size() <= 90 &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") ==
               std::string::npos && fs::path(name).filename() == name &&
           name.compare(name.size() - std::strlen(suffix), std::strlen(suffix), suffix) == 0;
}
std::string file_stamp() {
    const auto now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32]{};
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}
bool regular(const fs::path& path, std::uintmax_t limit) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (ec || !fs::is_regular_file(status)) return false;
    const auto size = fs::file_size(path, ec);
    return !ec && size <= limit;
}
std::string bounded(std::string value) {
    if (value.size() > 1024) value.resize(1024);
    return value;
}
bool safe_field(const std::string& value) { return value.size() <= 1024; }
std::int64_t modified_time(const fs::path& path) {
    std::error_code ec;
    const auto time = fs::last_write_time(path, ec);
    if (ec) return 0;
    return std::chrono::duration_cast<std::chrono::seconds>(
        time - fs::file_time_type::clock::now() + std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string json(const std::string& value) {
    std::string result = "\"";
    static constexpr char hex[] = "0123456789abcdef";
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\') { result += '\\'; result += static_cast<char>(c); }
        else if (c < 32) { result += "\\u00"; result += hex[c >> 4]; result += hex[c & 15]; }
        else result += static_cast<char>(c);
    }
    return result + '"';
}
bool safe_directory(const fs::path& path) {
    std::error_code ec;
    return fs::is_directory(fs::symlink_status(path, ec)) && !ec;
}
bool read_lan_header(std::istream& in, LanSession& session, std::size_t& count, bool& has_port_scope) {
    std::string magic;
    auto& s = session.snapshot;
    if (!(in >> magic) || (magic != "MARAUDER_LAN_1" && magic != "MARAUDER_LAN_2")) return false;
    has_port_scope = magic == "MARAUDER_LAN_2";
    return
        static_cast<bool>(in >> session.created >> std::quoted(session.interface.name) >>
          std::quoted(session.interface.address) >> std::quoted(session.interface.netmask) >>
          session.interface.default_route >> session.methods >> s.tested >> s.total >> session.partial >>
          s.service_scan >> std::quoted(s.port_scope) >> count) && count <= max_hosts &&
        safe_field(session.interface.name) && safe_field(session.interface.address) &&
        safe_field(session.interface.netmask) && safe_field(s.port_scope);
}
}

fs::path directory(Kind kind) {
    const char* home = std::getenv("HOME");
    const auto root = (home && *home ? fs::path(home) : fs::temp_directory_path()) /
                      "Documents" / "Marauder";
    return root / (kind == Kind::Lan ? "lan" : "bluetooth");
}

std::vector<File> list(Kind kind) {
    std::vector<File> result;
    const auto root = directory(kind);
    if (!safe_directory(root)) return result;
    std::error_code ec;
    for (const auto& item : fs::directory_iterator(root, ec)) {
        if (ec || result.size() >= 256) break;
        const auto name = item.path().filename().string();
        const auto limit = kind == Kind::Lan ? max_lan_bytes : max_ble_bytes;
        if (!valid_name(kind, name) || !regular(item.path(), limit)) continue;
        const auto bytes = fs::file_size(item.path(), ec);
        if (ec) { ec.clear(); continue; }
        File file{name, bytes, modified_time(item.path()), 0, false};
        if (kind == Kind::Lan) {
            std::ifstream in(item.path(), std::ios::binary);
            LanSession header;
            std::size_t count = 0;
            bool has_port_scope = false;
            if (!read_lan_header(in, header, count, has_port_scope)) continue;
            file.reports = count;
            file.partial = header.partial;
        } else if (bytes) {
            std::ifstream in(item.path(), std::ios::binary);
            const auto tail_bytes = static_cast<std::streamoff>(std::min<std::uintmax_t>(bytes, 256));
            in.seekg(-tail_bytes, std::ios::end);
            std::string tail(static_cast<std::size_t>(tail_bytes), '\0');
            in.read(tail.data(), tail_bytes);
            const auto marker = tail.rfind("\"reports\":");
            if (marker != std::string::npos) {
                std::istringstream count_in(tail.substr(marker + 10));
                count_in >> file.reports;
            }
        }
        result.push_back(std::move(file));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.modified == b.modified ? a.name > b.name : a.modified > b.modified;
    });
    return result;
}

bool save_lan(const LanSession& session, std::string& name, std::string& error) {
    if (session.snapshot.hosts.empty()) { error = "No LAN hosts to save"; return false; }
    if (session.snapshot.hosts.size() > max_hosts) { error = "LAN list is too large"; return false; }
    std::ostringstream data;
    const auto& s = session.snapshot;
    data << "MARAUDER_LAN_2\n" << session.created << ' '
         << std::quoted(bounded(session.interface.name)) << ' '
         << std::quoted(bounded(session.interface.address)) << ' '
         << std::quoted(bounded(session.interface.netmask)) << ' '
         << session.interface.default_route << ' ' << session.methods << ' '
         << s.tested << ' ' << s.total << ' ' <<
            (session.partial || s.scanning || (s.total && s.tested < s.total) || s.probing_ports ||
             (s.port_total && s.port_checked < s.port_total)) << ' ' << s.service_scan << ' '
         << std::quoted(bounded(s.port_scope)) << ' ' << s.hosts.size() << '\n';
    for (const auto& host : s.hosts) {
        if (host.open_ports.size() > max_ports || host.advertised_services.size() > max_services) {
            error = "Host evidence exceeds archive limits"; return false;
        }
        data << std::quoted(bounded(host.ip)) << ' ' << std::quoted(bounded(host.mac)) << ' '
             << std::quoted(bounded(host.discovery)) << ' ' << std::quoted(bounded(host.os_hint)) << ' '
             << std::quoted(bounded(host.os_evidence)) << ' ' << std::quoted(bounded(host.device_type)) << ' '
             << host.os_confidence << ' ' << host.observed_ttl << ' ' << host.ports_scanned << ' '
             << host.ports_checked << ' ' << host.ports_total << ' ' << host.ports_refused << ' '
             << host.ports_no_response << ' ' << host.ports_errors << ' '
             << std::quoted(bounded(host.ports_interface)) << ' '
             << std::quoted(bounded(host.ports_observed_at)) << ' '
             << std::quoted(bounded(host.ports_scope)) << ' '
             << std::quoted(bounded(host.dns_ptr)) << ' ' << std::quoted(bounded(host.mdns_ptr)) << ' '
             << host.identity_checked << ' ' << host.open_ports.size() << ' '
             << host.advertised_services.size() << '\n';
        for (const auto& port : host.open_ports)
            data << port.number << ' ' << std::quoted(bounded(port.service)) << '\n';
        for (const auto& service : host.advertised_services)
            data << std::quoted(bounded(service)) << '\n';
    }
    if (data.str().size() > max_lan_bytes) { error = "LAN archive exceeds 8 MiB"; return false; }
    auto root = directory(Kind::Lan);
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec || !safe_directory(root)) { error = "LAN storage unavailable"; return false; }
    for (unsigned index = 0; index < 100; ++index) {
        name = "lan-" + file_stamp() + "-" + std::to_string(index) + ".lan";
        const auto target = root / name, temp = root / (name + ".tmp");
        if (fs::exists(target, ec)) continue;
        { std::ofstream out(temp, std::ios::binary | std::ios::trunc); out << data.str(); out.flush();
          if (!out) { fs::remove(temp, ec); error = "LAN write failed"; return false; } }
        fs::rename(temp, target, ec);
        if (!ec) return true;
        fs::remove(temp, ec);
        error = "Could not commit LAN archive"; return false;
    }
    error = "Could not choose LAN filename"; return false;
}

bool load_lan(const std::string& name, LanSession& session, std::string& error) {
    if (!valid_name(Kind::Lan, name) || !regular(directory(Kind::Lan) / name, max_lan_bytes)) {
        error = "Invalid or unavailable LAN archive"; return false;
    }
    std::ifstream in(directory(Kind::Lan) / name, std::ios::binary);
    LanSession parsed;
    std::size_t count = 0;
    auto& s = parsed.snapshot;
    bool has_port_scope = false;
    if (!read_lan_header(in, parsed, count, has_port_scope)) {
        error = "LAN archive header is invalid"; return false;
    }
    s.hosts.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        lan::Host h;
        std::size_t ports = 0, services = 0;
        const bool first = static_cast<bool>(in >> std::quoted(h.ip) >> std::quoted(h.mac) >> std::quoted(h.discovery) >>
              std::quoted(h.os_hint) >> std::quoted(h.os_evidence) >> std::quoted(h.device_type) >>
              h.os_confidence >> h.observed_ttl >> h.ports_scanned >> h.ports_checked >>
              h.ports_total >> h.ports_refused >> h.ports_no_response >> h.ports_errors >>
              std::quoted(h.ports_interface) >> std::quoted(h.ports_observed_at));
        if (has_port_scope && !(in >> std::quoted(h.ports_scope))) {
            error = "LAN port scope is invalid"; return false;
        }
        const bool second = static_cast<bool>(in >> std::quoted(h.dns_ptr) >>
            std::quoted(h.mdns_ptr) >> h.identity_checked >> ports >> services);
        if (!first || !second ||
            ports > max_ports || services > max_services || h.os_confidence > 100 ||
            !safe_field(h.ip) || !safe_field(h.mac) || !safe_field(h.discovery) ||
            !safe_field(h.os_hint) || !safe_field(h.os_evidence) || !safe_field(h.device_type) ||
            !safe_field(h.ports_interface) || !safe_field(h.ports_observed_at) ||
            !safe_field(h.ports_scope) ||
            !safe_field(h.dns_ptr) || !safe_field(h.mdns_ptr)) {
            error = "LAN host evidence is invalid"; return false;
        }
        for (std::size_t j = 0; j < ports; ++j) {
            lan::Port p;
            if (!(in >> p.number >> std::quoted(p.service)) || p.number < 1 || p.number > 65535 ||
                !safe_field(p.service)) { error = "LAN port evidence is invalid"; return false; }
            h.open_ports.push_back(std::move(p));
        }
        for (std::size_t j = 0; j < services; ++j) {
            std::string value;
            if (!(in >> std::quoted(value)) || !safe_field(value)) {
                error = "LAN service evidence is invalid"; return false;
            }
            h.advertised_services.push_back(std::move(value));
        }
        s.hosts.push_back(std::move(h));
    }
    s.scanning = false;
    s.probing_ports = false;
    s.status = "Saved LAN session";
    session = std::move(parsed);
    return true;
}

bool BleWriter::start(const std::string& adapter, std::string& error) {
    stop();
    const auto root = directory(Kind::Bluetooth);
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec || !safe_directory(root)) { error = "Bluetooth storage unavailable"; return false; }
    const auto space = fs::space(root, ec);
    if (ec || space.available < reserve_bytes + 1024 * 1024) {
        error = "Not enough free space for Bluetooth capture"; return false;
    }
    for (unsigned index = 0; index < 100; ++index) {
        const auto candidate = "ble-" + file_stamp() + "-" + std::to_string(index) + ".ble.jsonl";
        if (fs::exists(root / candidate, ec)) continue;
        output_.open(root / candidate, std::ios::binary | std::ios::out | std::ios::trunc);
        if (!output_) { error = "Could not open Bluetooth capture"; return false; }
        name_ = candidate;
        adapter_ = adapter;
        count_ = 0;
        output_ << "{\"format\":\"marauder-ble-adv-v1\",\"adapter\":" << json(adapter)
                << ",\"started\":" << std::time(nullptr) << "}\n";
        output_.flush();
        if (!output_) { stop(); error = "Could not write Bluetooth header"; return false; }
        return true;
    }
    error = "Could not choose Bluetooth filename"; return false;
}
bool BleWriter::append(const BluetoothObservation& report, std::string& error) {
    if (!active()) { error = "Bluetooth recording is off"; return false; }
    if (report.raw_ad.size() > 1024 ||
        static_cast<std::uintmax_t>(output_.tellp()) + 2048 > max_ble_bytes) {
        error = "Bluetooth capture reached 64 MiB"; stop(); return false;
    }
    if ((count_ & 255u) == 0) {
        std::error_code ec;
        const auto space = fs::space(directory(Kind::Bluetooth), ec);
        if (ec || space.available < reserve_bytes + 4096) {
            error = "Bluetooth capture stopped: low storage"; stop(); return false;
        }
    }
    output_ << "{\"time_ms\":" << std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count()
            << ",\"adapter\":" << json(adapter_) << ",\"address\":" << json(report.address)
            << ",\"address_type\":" << json(report.address_type)
            << ",\"rssi_dbm\":" << report.rssi << ",\"adv_data_hex\":" << json(report.raw_ad)
            << "}\n";
    if ((++count_ & 15u) == 0) output_.flush();
    if (!output_) { error = "Bluetooth capture write failed"; stop(); return false; }
    return true;
}
void BleWriter::stop() {
    if (output_.is_open()) {
        if (output_) output_ << "{\"ended\":" << std::time(nullptr) <<
                              ",\"reports\":" << count_ << "}\n";
        output_.flush();
        output_.close();
    }
}

bool export_to_usb(Kind kind, const std::string& name, const fs::path& mount, std::string& error) {
    const auto source = directory(kind) / name;
    const auto limit = kind == Kind::Lan ? max_lan_bytes : max_ble_bytes;
    if (!valid_name(kind, name) || !regular(source, limit) || !safe_directory(mount)) {
        error = "Source file or USB mount is unavailable"; return false;
    }
    std::error_code ec;
    const auto marauder = mount / "Marauder";
    if (fs::exists(marauder, ec) && !safe_directory(marauder)) {
        error = "Unsafe USB destination"; return false;
    }
    fs::create_directory(marauder, ec);
    if (ec && !safe_directory(marauder)) { error = "Could not create USB Marauder folder"; return false; }
    const auto destination = marauder / (kind == Kind::Lan ? "lan" : "bluetooth");
    if (fs::exists(destination, ec) && !safe_directory(destination)) {
        error = "Unsafe USB evidence folder"; return false;
    }
    fs::create_directory(destination, ec);
    if (ec && !safe_directory(destination)) { error = "Could not create USB evidence folder"; return false; }
    const auto available = fs::space(destination, ec);
    if (ec || available.available < fs::file_size(source, ec)) {
        error = "USB storage is full or unavailable"; return false;
    }
    const auto target = destination / name;
    if (fs::exists(target, ec) && !regular(target, limit)) {
        error = "Unsafe USB destination file"; return false;
    }
    const auto temp = destination / (name + ".part");
    if (fs::exists(temp, ec)) { error = "USB staging file already exists"; return false; }
    fs::copy_file(source, temp, fs::copy_options::none, ec);
    if (ec || fs::file_size(temp, ec) != fs::file_size(source, ec)) {
        fs::remove(temp, ec); error = "USB copy failed"; return false;
    }
    fs::rename(temp, target, ec);
    if (ec) { fs::remove(temp, ec); error = "USB commit failed"; return false; }
    return true;
}
} // namespace platform::evidence
