// SPDX-License-Identifier: AGPL-3.0-only
#include "gps_log.h"
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <system_error>
#if defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace platform::gps {
namespace {
std::string timestamp(const char* pattern) {
    const auto now = std::chrono::system_clock::now();
    const auto t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buffer[32]{};
    std::strftime(buffer, sizeof(buffer), pattern, &tm);
    return buffer;
}
std::string quote(const std::string& value, bool* formula_escaped = nullptr) {
    std::string result = "\"";
    // SSIDs and BLE names are byte strings. Keep valid UTF-8 and represent
    // malformed bytes as ASCII escapes so the uploader can always decode CSV.
    std::string safe;
    static constexpr char hex[] = "0123456789ABCDEF";
    for (std::size_t i = 0; i < value.size();) {
        const auto c = static_cast<unsigned char>(value[i]);
        if (c < 0x80) {
            safe += (c < 32 || c == 127) ? ' ' : static_cast<char>(c);
            ++i;
            continue;
        }
        const unsigned count = c >= 0xC2 && c <= 0xDF ? 2 :
                               c >= 0xE0 && c <= 0xEF ? 3 :
                               c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        bool valid = count && i + count <= value.size();
        if (valid) {
            const auto second = static_cast<unsigned char>(value[i + 1]);
            valid = second >= 0x80 && second <= 0xBF &&
                !(c == 0xE0 && second < 0xA0) && !(c == 0xED && second > 0x9F) &&
                !(c == 0xF0 && second < 0x90) && !(c == 0xF4 && second > 0x8F);
            for (unsigned j = 2; valid && j < count; ++j) {
                const auto tail = static_cast<unsigned char>(value[i + j]);
                valid = tail >= 0x80 && tail <= 0xBF;
            }
        }
        if (valid) { safe.append(value, i, count); i += count; }
        else { safe += "\\x"; safe += hex[c >> 4]; safe += hex[c & 15]; ++i; }
    }
    // A CSV log may be opened in a spreadsheet; prevent formula execution.
    const auto first = safe.find_first_not_of(' ');
    const bool escaped = first != std::string::npos &&
        (safe[first] == '=' || safe[first] == '+' || safe[first] == '-' || safe[first] == '@');
    if (formula_escaped) *formula_escaped = escaped;
    if (escaped)
        safe.insert(first, 1, '\'');
    for (char c : safe) {
        if (c == '"') result += "\"\"";
        else result += c;
    }
    return result + '"';
}
}
std::filesystem::path Log::directory() {
    const char* home = std::getenv("HOME");
    return (home && *home ? std::filesystem::path(home) : std::filesystem::temp_directory_path()) /
           "Documents" / "Marauder" / "gps";
}
bool Log::start(LogKind kind, unsigned reserve_mib, std::string& error) {
    stop();
    std::error_code ec;
    const auto root = directory();
    std::filesystem::create_directories(root, ec);
    if (ec) { error = "Cannot create GPS folder"; return false; }
    const auto space = std::filesystem::space(root, ec);
    if (ec || space.available < (static_cast<std::uint64_t>(reserve_mib) + 1) * 1048576ULL)
        { error = "Storage reserve reached"; return false; }
    kind_ = kind;
    count_ = 0;
    bluetooth_count_ = 0;
    reserve_mib_ = reserve_mib;
    const auto stem = std::string(kind == LogKind::Track ? "track_" : "wardrive_") +
                      timestamp("%Y%m%d_%H%M%S");
    path_ = root / (stem + ".csv");
    for (unsigned i = 1; std::filesystem::exists(path_, ec) && i < 100; ++i)
        path_ = root / (stem + "_" + std::to_string(i) + ".csv");
    if (ec || std::filesystem::exists(path_)) { error = "Cannot name GPS file"; return false; }
    file_.open(path_, std::ios::out | std::ios::trunc);
    if (!file_) { error = "Cannot open GPS file"; return false; }
    std::filesystem::permissions(path_, std::filesystem::perms::owner_read |
        std::filesystem::perms::owner_write, std::filesystem::perm_options::replace, ec);
    if (ec) { stop(); std::filesystem::remove(path_); error = "Cannot protect GPS file"; return false; }
    file_ << (kind == LogKind::Track ? "utc,latitude,longitude\n" :
             "utc,radio,address,name,channel,rssi_dbm,security,address_type,latitude,longitude,frequency_mhz,name_escaped\n");
    file_.flush();
    if (!file_) { stop(); error = "Cannot write GPS file"; return false; }
    error.clear();
    return true;
}
std::string Log::coordinates(int32_t latitude_e7, int32_t longitude_e7,
                             int frequency_mhz, bool with_frequency) {
    std::ostringstream row;
    row << std::fixed << std::setprecision(7) << static_cast<double>(latitude_e7) / 1e7 << ','
        << static_cast<double>(longitude_e7) / 1e7;
    if (with_frequency) {
        row << ',';
        if (frequency_mhz > 0) row << frequency_mhz;
    }
    return row.str();
}
bool Log::append_row(const std::string& row) {
    if (!file_) return false;
    if (count_ % 32 == 0) {
        std::error_code ec;
        const auto space = std::filesystem::space(path_.parent_path(), ec);
        if (ec || space.available < (static_cast<std::uint64_t>(reserve_mib_) + 1) * 1048576ULL)
            { stop(); return false; }
    }
    const auto offset = file_.tellp();
    file_ << row << '\n';
    file_.flush();
    if (!file_) {
        file_.close();
        std::error_code ec;
        if (offset != std::streampos(-1))
            std::filesystem::resize_file(path_, static_cast<std::uintmax_t>(
                static_cast<std::streamoff>(offset)), ec);
        return false;
    }
    ++count_;
    return true;
}
bool Log::position(int32_t latitude_e7, int32_t longitude_e7) {
    if (!active() || kind_ != LogKind::Track) return false;
    return append_row(timestamp("%Y-%m-%dT%H:%M:%SZ") + ',' +
                      coordinates(latitude_e7, longitude_e7));
}
bool Log::access_point(const std::string& bssid, const std::string& ssid,
                       int channel, int frequency_mhz, int rssi, const std::string& security,
                       int32_t latitude_e7, int32_t longitude_e7) {
    if (!active() || kind_ != LogKind::Wardrive || bssid.empty()) return false;
    const auto id = "wifi:" + bssid;
    if (seen_.find(id) != seen_.end()) return true;
    bool name_escaped = false;
    const auto safe_name = quote(ssid, &name_escaped);
    std::ostringstream row;
    row << timestamp("%Y-%m-%dT%H:%M:%SZ") << ",WiFi," << quote(bssid) << ',' << safe_name
        << ',' << channel << ',';
    if (rssi > -128) row << rssi;
    row << ',' << quote(security) << ",," << coordinates(latitude_e7, longitude_e7, frequency_mhz, true)
        << ',' << (name_escaped ? '1' : '0');
    if (!append_row(row.str())) return false;
    seen_.insert(id);
    return true;
}
bool Log::bluetooth_device(const std::string& address, const std::string& name,
                           int rssi, const std::string& address_type,
                           int32_t latitude_e7, int32_t longitude_e7) {
    if (!active() || kind_ != LogKind::Wardrive || address.empty()) return false;
    const auto id = "bt:" + address;
    if (seen_.find(id) != seen_.end()) return true;
    bool name_escaped = false;
    const auto safe_name = quote(name, &name_escaped);
    std::ostringstream row;
    row << timestamp("%Y-%m-%dT%H:%M:%SZ") << ",Bluetooth," << quote(address) << ','
        << safe_name << ",,";
    if (rssi > -128) row << rssi;
    row << ",," << quote(address_type) << ',' << coordinates(latitude_e7, longitude_e7, 0, true)
        << ',' << (name_escaped ? '1' : '0');
    if (!append_row(row.str())) return false;
    seen_.insert(id);
    ++bluetooth_count_;
    return true;
}
bool Log::sync() {
    if (!file_.is_open()) return false;
    file_.flush();
    if (!file_) { stop(); return false; }
#if defined(__linux__)
    const int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { stop(); return false; }
    const bool ok = fsync(fd) == 0;
    close(fd);
    if (!ok) { stop(); return false; }
#endif
    return true;
}
void Log::stop() {
    if (file_.is_open()) file_.close();
    seen_.clear();
}
void Log::reset() {
    stop();
    count_ = 0;
    bluetooth_count_ = 0;
    path_.clear();
}
}
