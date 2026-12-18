// SPDX-License-Identifier: AGPL-3.0-only
#include "pcap_capture.h"
#include "raw_wifi.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <system_error>
#include <tuple>

#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(__linux__) && !USE_DESKTOP
#include <poll.h>
#endif

namespace platform::pcap {
namespace {
unsigned le16(const uint8_t* p) { return unsigned(p[0]) | (unsigned(p[1]) << 8); }
unsigned le32(const uint8_t* p) { return le16(p) | (le16(p + 2) << 16); }
unsigned be16(const uint8_t* p) { return (unsigned(p[0]) << 8) | p[1]; }
std::size_t align_to(std::size_t n, std::size_t a) { return (n + a - 1) & ~(a - 1); }
bool nonzero(const uint8_t* p, std::size_t n) {
    return std::any_of(p, p + n, [](uint8_t value) { return value != 0; });
}
bool unicast(const uint8_t* p) { return !(p[0] & 1) && nonzero(p, 6); }
std::string mac_text(const uint8_t* p) {
    char text[18];
    std::snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x",
                  p[0], p[1], p[2], p[3], p[4], p[5]);
    return text;
}
bool mac_is(const uint8_t* bytes, const std::string& text) {
    unsigned value[6]{}; char extra{};
    if (std::sscanf(text.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x%c",
                    &value[0], &value[1], &value[2], &value[3], &value[4], &value[5], &extra) != 6)
        return false;
    for (unsigned i = 0; i < 6; ++i) if (value[i] > 255 || bytes[i] != value[i]) return false;
    return true;
}
bool radiotap_frame(const uint8_t* data, std::size_t size, const uint8_t*& frame,
                    std::size_t& length, int& frequency) {
    if (!data || size < 8 || data[0] != 0) return false;
    const auto header = static_cast<std::size_t>(le16(data + 2));
    if (header < 8 || header > size) return false;
    std::size_t bitmap_end = 4; unsigned present{};
    do {
        if (bitmap_end + 4 > header) return false;
        present = le32(data + bitmap_end); bitmap_end += 4;
    } while (present & 0x80000000u);
    const auto first = le32(data + 4);
    std::size_t cursor = bitmap_end;
    bool trailing_fcs = false;
    bool bad_fcs = false;
    constexpr unsigned widths[] = {8, 1, 1, 4, 2, 1};
    constexpr unsigned aligns[] = {8, 1, 1, 2, 2, 1};
    for (unsigned bit = 0; bit <= 5; ++bit) {
        if (!(first & (1u << bit))) continue;
        cursor = align_to(cursor, aligns[bit]);
        if (cursor + widths[bit] > header) return false;
        if (bit == 1) {
            trailing_fcs = (data[cursor] & 0x10) != 0;
            bad_fcs = (data[cursor] & 0x40) != 0;
        }
        if (bit == 3) frequency = static_cast<int>(le16(data + cursor));
        cursor += widths[bit];
    }
    if (bad_fcs) return false;
    frame = data + header; length = size - header;
    if (trailing_fcs) { if (length < 4) return false; length -= 4; }
    return true;
}
bool exact_tlvs(const uint8_t* data, std::size_t length) {
    for (std::size_t pos = 0; pos < length;) {
        if (pos + 2 > length || pos + 2 + data[pos + 1] > length) return false;
        pos += 2 + data[pos + 1];
    }
    return true;
}
bool parse_key_data(const uint8_t* data, std::size_t length, bool& pmkid) {
    pmkid = false;
    for (std::size_t pos = 0; pos < length;) {
        if (pos + 2 > length) return false;
        const auto body_length = static_cast<std::size_t>(data[pos + 1]);
        if (body_length > length - pos - 2) return false;
        const auto* body = data + pos + 2;
        if (data[pos] == 0xdd && body_length >= 3 &&
            body[0] == 0x00 && body[1] == 0x0f && body[2] == 0xac) {
            if (body_length < 4) return false;
            if (body[3] == 4) {
                if (body_length != 20) return false;
                pmkid = true;
            }
        }
        pos += 2 + body_length;
    }
    return true;
}
bool write_all(int fd, const void* data, std::size_t size) {
#if defined(__linux__)
    const auto* bytes = static_cast<const uint8_t*>(data);
    while (size) {
        const auto written = ::write(fd, bytes, size);
        if (written < 0) { if (errno == EINTR) continue; return false; }
        if (!written) return false;
        bytes += written; size -= static_cast<std::size_t>(written);
    }
    return true;
#else
    (void)fd; (void)data; (void)size; return false;
#endif
}
bool put32(int fd, std::uint32_t value) {
    const std::array<char, 4> bytes{{static_cast<char>(value), static_cast<char>(value >> 8),
                                     static_cast<char>(value >> 16), static_cast<char>(value >> 24)}};
    return write_all(fd, bytes.data(), bytes.size());
}

std::string local_stamp(std::time_t value, const char* pattern) {
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &value);
#else
    localtime_r(&value, &tm);
#endif
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), pattern, &tm);
    return buffer.data();
}
} // namespace

std::filesystem::path directory() {
    const char* home = std::getenv("HOME");
    return (home && *home ? std::filesystem::path(home) : std::filesystem::temp_directory_path()) /
           "Documents" / "Marauder" / "pcap";
}

bool matches_packet(const uint8_t* data, std::size_t length, const Filter& filter) {
    if (filter.scope == Scope::All) return true;
    if (filter.scope == Scope::Handshake)
        return inspect_handshake_packet(data, length, filter).kind != HandshakePacket::Ignore;
    platform::wireless::FrameSummary frame;
    return platform::wireless::parse_frame_summary(data, length, frame) &&
           platform::wireless::frame_matches_target(frame, filter.mac, filter.frequency_mhz);
}

HandshakeObservation inspect_handshake_packet(const uint8_t* data, std::size_t length,
                                              const Filter& filter) {
    HandshakeObservation result;
    if (filter.scope != Scope::Handshake || filter.mac.empty() || filter.station.empty() ||
        filter.frequency_mhz <= 0) return result;
    const uint8_t* frame{}; std::size_t frame_length{}; int frequency{};
    if (!radiotap_frame(data, length, frame, frame_length, frequency) ||
        frequency != filter.frequency_mhz || frame_length < 24) return result;
    const auto control = le16(frame);
    if ((control & 3) != 0 || (control & (0x0400 | 0x4000)) || (le16(frame + 22) & 0x000f))
        return result;
    const auto type = (control >> 2) & 3, subtype = (control >> 4) & 15;
    if (type == 0 && subtype == 8) {
        static constexpr uint8_t broadcast[6]{0xff,0xff,0xff,0xff,0xff,0xff};
        if ((control & 0x0300) || frame_length < 36 ||
            !std::equal(frame + 4, frame + 10, broadcast) ||
            !mac_is(frame + 10, filter.mac) || !mac_is(frame + 16, filter.mac) ||
            !exact_tlvs(frame + 36, frame_length - 36)) return result;
        result.kind = HandshakePacket::Beacon;
        return result;
    }
    if (type != 2 || (subtype != 0 && subtype != 8) ||
        (control & 0x0300) == 0 || (control & 0x0300) == 0x0300)
        return result;
    const bool from_client = (control & 0x0300) == 0x0100;
    const auto* station = frame + (from_client ? 10 : 4);
    if (!unicast(station) || !mac_is(frame + (from_client ? 4 : 10), filter.mac) ||
        !mac_is(frame + 16, filter.mac)) return result;
    std::size_t payload_offset = 24;
    if (subtype == 8) {
        if (frame_length < payload_offset + 2) return result;
        const auto qos = le16(frame + payload_offset);
        if (qos & 0x0080) return result;
        payload_offset += 2;
        if (control & 0x8000) {
            if (frame_length < payload_offset + 4) return result;
            payload_offset += 4;
        }
    } else if (control & 0x8000) {
        return result;
    }
    if (frame_length < payload_offset + 8 + 99) return result;
    static constexpr uint8_t llc[8]{0xaa,0xaa,0x03,0,0,0,0x88,0x8e};
    if (!std::equal(frame + payload_offset, frame + payload_offset + 8, llc)) return result;
    const auto* key = frame + payload_offset + 8;
    const auto available = frame_length - payload_offset - 8;
    if (key[0] < 1 || key[0] > 3 || key[1] != 3) return result;
    const auto declared = static_cast<std::size_t>(be16(key + 2));
    if (declared + 4 != available || declared < 95 || (key[4] != 2 && key[4] != 254)) return result;
    const auto info = be16(key + 5), version = info & 7;
    const auto key_data_length = static_cast<std::size_t>(be16(key + 97));
    if (version < 1 || version > 3 || !(info & 0x0008) ||
        (info & (0x0030 | 0x0400 | 0x0800 | 0x2000 | 0x4000 | 0x8000)) ||
        declared != 95 + key_data_length || 99 + key_data_length != available) return result;
    const bool install = info & 0x0040, ack = info & 0x0080, mic = info & 0x0100;
    const bool secure = info & 0x0200, encrypted = info & 0x1000;
    unsigned message{};
    if (!from_client && ack && !mic && !install && !secure && !encrypted) message = 1;
    else if (from_client && !ack && mic && !install && !secure && !encrypted &&
             (version != 1 || key_data_length != 0)) message = 2;
    else if (!from_client && ack && mic && install && secure) message = 3;
    else if (from_client && !ack && mic && !install && !encrypted && key_data_length == 0 &&
             (secure || version == 1)) message = 4;
    else return result;
    if ((message == 1 || message == 2 || message == 3) && !nonzero(key + 17, 32)) return result;
    bool pmkid = false;
    if (!encrypted && !parse_key_data(key + 99, key_data_length, pmkid)) return result;
    result.kind = HandshakePacket::Eapol;
    result.station = mac_text(station);
    result.evidence.message = message;
    for (unsigned i = 0; i < 8; ++i) result.evidence.replay =
        (result.evidence.replay << 8) | key[9 + i];
    std::copy_n(key + 17, 32, result.evidence.nonce.begin());
    result.client_transmitted = from_client;
    result.pmkid = pmkid;
    return result;
}

void HandshakeCoherence::observe(const HandshakeObservation& observation) {
    if (observation.kind != HandshakePacket::Eapol) return;
    const auto& evidence = observation.evidence;
    if (evidence.message == 1 && !observation.client_transmitted) {
        if (have_m1 && replay == evidence.replay && anonce == evidence.nonce) return;
        have_m1 = true; have_m2 = have_m3 = coherent_complete = false;
        replay = evidence.replay; anonce = evidence.nonce;
    } else if (evidence.message == 2 && observation.client_transmitted && have_m1 &&
               evidence.replay == replay) have_m2 = true;
    else if (evidence.message == 3 && !observation.client_transmitted && have_m2 &&
             replay != std::numeric_limits<std::uint64_t>::max() &&
             evidence.replay == replay + 1 && evidence.nonce == anonce) have_m3 = true;
    else if (evidence.message == 4 && observation.client_transmitted && have_m3 &&
             replay != std::numeric_limits<std::uint64_t>::max() &&
             evidence.replay == replay + 1) coherent_complete = true;
}

namespace {
Category category_for_name(const std::string& name) {
    if (name.rfind("handshake_", 0) == 0) return Category::Handshake;
    if (name.rfind("ap_", 0) == 0) return Category::AccessPoint;
    if (name.rfind("station_", 0) == 0) return Category::Station;
    if (name.rfind("capture_", 0) == 0) return Category::Raw;
    return Category::Other;
}
std::string handshake_ap(const std::string& name) {
    const auto start = name.rfind("handshake_complete_", 0) == 0 ? 19u : 10u;
    if (name.size() <= start + 12 || name[start + 12] != '_') return {};
    std::string mac;
    for (unsigned i = 0; i < 12; ++i) {
        const auto ch = static_cast<unsigned char>(name[start + i]);
        if (!std::isxdigit(ch)) return {};
        if (i && i % 2 == 0) mac += ':';
        mac += static_cast<char>(std::tolower(ch));
    }
    return mac;
}
std::uint32_t pcap_u32(const uint8_t* data, bool big) {
    return big ? (std::uint32_t(data[0]) << 24) | (std::uint32_t(data[1]) << 16) |
                     (std::uint32_t(data[2]) << 8) | data[3] :
                 std::uint32_t(data[0]) | (std::uint32_t(data[1]) << 8) |
                     (std::uint32_t(data[2]) << 16) | (std::uint32_t(data[3]) << 24);
}
HandshakeStatus inspect_saved_handshake(const std::filesystem::path& path,
                                       const std::string& ap, std::uintmax_t bytes) {
    constexpr std::uintmax_t max_scan = 8 * 1048576;
    if (ap.empty() || bytes < 24 || bytes > max_scan) return HandshakeStatus::Unverified;
    std::ifstream in(path, std::ios::binary);
    std::array<uint8_t, 24> header{};
    if (!in.read(reinterpret_cast<char*>(header.data()), header.size())) return HandshakeStatus::Unverified;
    constexpr std::array<uint8_t, 4> big_magic{{0xa1, 0xb2, 0xc3, 0xd4}};
    constexpr std::array<uint8_t, 4> little_magic{{0xd4, 0xc3, 0xb2, 0xa1}};
    const bool big = std::equal(header.begin(), header.begin() + 4, big_magic.begin());
    const bool little = std::equal(header.begin(), header.begin() + 4, little_magic.begin());
    if ((!big && !little) || pcap_u32(header.data() + 20, big) != 127 ||
        header[4 + (big ? 1 : 0)] != 2 || header[6 + (big ? 1 : 0)] != 4)
        return HandshakeStatus::Unverified;
    std::array<uint8_t, 16> record{};
    std::array<uint8_t, 65535> packet{};
    std::map<std::string, HandshakeCoherence> stations;
    bool inspected_any = false;
    while (true) {
        in.read(reinterpret_cast<char*>(record.data()), record.size());
        if (in.gcount() == 0 && in.eof()) break;
        if (in.gcount() != static_cast<std::streamsize>(record.size())) return HandshakeStatus::Unverified;
        const auto length = pcap_u32(record.data() + 8, big);
        if (!length || length > packet.size() || length > pcap_u32(record.data() + 12, big) ||
            !in.read(reinterpret_cast<char*>(packet.data()), length)) return HandshakeStatus::Unverified;
        const uint8_t* frame{}; std::size_t frame_length{}; int frequency{};
        if (!radiotap_frame(packet.data(), length, frame, frame_length, frequency) || frequency <= 0) continue;
        inspected_any = true;
        const auto observed = inspect_handshake_packet(packet.data(), length,
            {Scope::Handshake, ap, frequency, "ff:ff:ff:ff:ff:ff"});
        if (observed.kind == HandshakePacket::Eapol) {
            auto& station = stations[observed.station];
            station.observe(observed);
            if (station.complete()) return HandshakeStatus::Complete;
        }
    }
    return inspected_any ? HandshakeStatus::NotSeen : HandshakeStatus::Unverified;
}
}

HandshakeDecision handshake_decision(bool failed, bool complete, unsigned elapsed_seconds,
                                     unsigned limit_seconds) {
    (void)elapsed_seconds;
    (void)limit_seconds;
    if (failed) return HandshakeDecision::Error;
    if (complete) return HandshakeDecision::Complete;
    return HandshakeDecision::Continue;
}

HandshakeArmDecision handshake_arm_decision(bool failed, bool complete, std::uint64_t accepted_frames,
                                             unsigned granted_frames, unsigned elapsed_seconds,
                                             unsigned granted_seconds) {
    if (failed) return HandshakeArmDecision::Error;
    if (complete) return HandshakeArmDecision::Complete;
    if (accepted_frames >= granted_frames || elapsed_seconds >= granted_seconds)
        return HandshakeArmDecision::Pause;
    return HandshakeArmDecision::Continue;
}

bool handshake_arm_deadline_safe(unsigned elapsed_ms, unsigned granted_seconds,
                                 unsigned margin_ms) noexcept {
    return std::uint64_t(elapsed_ms) + margin_ms < std::uint64_t(granted_seconds) * 1000u;
}

std::vector<FileInfo> list_files() {
    std::vector<FileInfo> files;
    using CacheEntry = std::tuple<std::uintmax_t, std::filesystem::file_time_type, HandshakeStatus>;
    static std::map<std::string, CacheEntry> handshake_cache;
    std::error_code error;
    const auto root = directory();
    if (!std::filesystem::exists(root, error)) return files;
    for (std::filesystem::directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error) || it->is_symlink(error) || it->path().extension() != ".pcap") continue;
        FileInfo item;
        item.name = it->path().filename().string();
        item.bytes = it->file_size(error);
        const auto modified = it->last_write_time(error);
        if (error) { error.clear(); continue; }
        item.category = category_for_name(item.name);
        if (item.category == Category::Handshake) {
            if (item.name.rfind("handshake_complete_", 0) == 0) item.handshake = HandshakeStatus::Complete;
            else {
                const auto path = it->path().string();
                const auto cached = handshake_cache.find(path);
                if (cached != handshake_cache.end() && std::get<0>(cached->second) == item.bytes &&
                    std::get<1>(cached->second) == modified) item.handshake = std::get<2>(cached->second);
                else {
                    item.handshake = inspect_saved_handshake(it->path(), handshake_ap(item.name), item.bytes);
                    handshake_cache[path] = {item.bytes, modified, item.handshake};
                }
            }
        }
        const auto system_time = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            modified - decltype(modified)::clock::now() + std::chrono::system_clock::now());
        item.modified = local_stamp(std::chrono::system_clock::to_time_t(system_time), "%Y-%m-%d %H:%M");
        files.push_back(std::move(item));
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        return a.modified == b.modified ? a.name > b.name : a.modified > b.modified;
    });
    return files;
}

bool Writer::open(const std::filesystem::path& path) {
#if defined(__linux__)
    fd_ = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd_ < 0) return false;
#else
    return false;
#endif
    if (!put32(fd_, 0xa1b2c3d4)) { close(); return false; }
    const std::array<char, 4> version{{2, 0, 4, 0}};
    const bool ok = write_all(fd_, version.data(), version.size()) &&
           put32(fd_, 0) && put32(fd_, 0) && put32(fd_, 65535) &&
           put32(fd_, 127); // LINKTYPE_IEEE802_11_RADIOTAP
    if (!ok) close();
    return ok;
}

bool Writer::append(const uint8_t* data, std::size_t length, std::uint64_t timestamp_us) {
    if (fd_ < 0 || !data || length == 0 || length > 65535) return false;
    std::array<uint8_t, 16> header{};
    const auto put = [&](unsigned offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) header[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    put(0, static_cast<std::uint32_t>(timestamp_us / 1000000));
    put(4, static_cast<std::uint32_t>(timestamp_us % 1000000));
    put(8, static_cast<std::uint32_t>(length));
    put(12, static_cast<std::uint32_t>(length));
    return write_all(fd_, header.data(), header.size()) && write_all(fd_, data, length);
}

bool Writer::close() {
    if (fd_ < 0) return true;
    const auto fd = fd_; fd_ = -1;
    return ::close(fd) == 0;
}
bool Writer::flush() {
#if defined(__linux__)
    return fd_ >= 0 && ::fsync(fd_) == 0;
#else
    return false;
#endif
}
Writer::~Writer() { (void)close(); }
Writer::Writer(Writer&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
Writer& Writer::operator=(Writer&& other) noexcept {
    if (this != &other) { (void)close(); fd_ = other.fd_; other.fd_ = -1; }
    return *this;
}

Capture::~Capture() { stop(); }

std::string Capture::path() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return path_;
}

Filter Capture::filter() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return filter_;
}

bool Capture::switch_handshake_target(const std::string& station) {
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    if (!active_ || station.empty()) return false;
    std::lock_guard<std::mutex> lock(data_mutex_);
    if (filter_.scope != Scope::Handshake) return false;
    if (handshake_target_.complete) return false;
    auto normalized = station;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (filter_.station == normalized) return true;
    filter_.station = normalized;
    handshake_target_.station = normalized;
    ++handshake_target_.epoch;
    return true;
}

std::uint64_t Capture::target_epoch() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return handshake_target_.epoch;
}

std::string Capture::handshake_completion_target() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return handshake_target_.completion_station;
}

HandshakeTargetSummary Capture::handshake_target_summary() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    const auto found = handshake_stations_.find(handshake_target_.station);
    const auto seen_mask = found == handshake_stations_.end() ? 0u : found->second.seen_mask;
    const auto pmkid_seen = found != handshake_stations_.end() && found->second.pmkid_seen;
    const auto target_complete = found != handshake_stations_.end() && found->second.coherence.complete();
    return {handshake_target_.station, handshake_target_.epoch, seen_mask,
            handshake_target_.complete, handshake_target_.completion_station,
            handshake_target_.completion_epoch, frames_.load(), beacons_.load(), eapol_frames_.load(),
            pmkid_seen, pmkid_frames_.load(), target_complete};
}

std::string Capture::start(int socket, unsigned reserve_mib, Filter filter) {
#if defined(__linux__) && !USE_DESKTOP
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    if (active_) { close(socket); return "Capture already active"; }
    if (failed_) { close(socket); return "Resolve prior PCAP failure first"; }
    if (filter.scope != Scope::All && (filter.mac.empty() || filter.frequency_mhz <= 0))
        { close(socket); return "Invalid capture target"; }
    if (filter.scope == Scope::Handshake && filter.station.empty())
        { close(socket); return "Invalid handshake target"; }
    if (thread_.joinable()) thread_.join();
    std::error_code error;
    const auto root = directory();
    std::filesystem::create_directories(root, error);
    if (error) { close(socket); return "Cannot create PCAP directory"; }
    const auto space = std::filesystem::space(root, error);
    if (error || space.available < (static_cast<std::uint64_t>(reserve_mib) + 4) * 1048576ULL)
        { close(socket); return "Storage reserve reached"; }
    const auto now = std::chrono::system_clock::now();
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::ostringstream name;
    const std::string prefix = filter.scope == Scope::AccessPoint ? "ap_" :
                               filter.scope == Scope::Station ? "station_" :
                               filter.scope == Scope::Handshake ? "handshake_" : "capture_";
    std::string identity = filter.mac;
    identity.erase(std::remove(identity.begin(), identity.end(), ':'), identity.end());
    name << prefix << (filter.scope == Scope::All ? "" : identity + "_")
         << local_stamp(std::chrono::system_clock::to_time_t(now), "%Y%m%d_%H%M%S")
         << '_' << std::setw(3) << std::setfill('0') << millis << ".pcap";
    auto file = root / name.str();
    for (unsigned suffix = 1; std::filesystem::exists(file, error) && suffix <= 99; ++suffix)
        file = root / (name.str().substr(0, name.str().size() - 5) + "_" + std::to_string(suffix) + ".pcap");
    if (error || std::filesystem::exists(file)) { close(socket); return "Cannot name PCAP file"; }
    const auto temporary = std::filesystem::path(file.string() + ".part");
    Writer writer;
    if (!writer.open(temporary)) { close(socket); return "Cannot open PCAP staging file"; }
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        path_ = file.string();
        temporary_path_ = temporary.string();
        filter_ = std::move(filter);
        handshake_target_ = {};
        handshake_stations_.clear();
        if (filter_.scope == Scope::Handshake) {
            std::transform(filter_.station.begin(), filter_.station.end(), filter_.station.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            handshake_target_.station = filter_.station;
            handshake_target_.epoch = 1;
        }
        stop_result_ = {};
    }
    frames_ = 0;
    beacons_ = eapol_frames_ = pmkid_frames_ = 0;
    failed_ = false;
    error_.clear();
    stop_ = false;
    active_ = true;
    try {
        thread_ = std::thread([this, socket, reserve_mib, writer = std::move(writer), root,
                               final_path = file, temporary]() mutable {
            std::array<uint8_t, 65535> buffer{};
            const auto fail = [this](const char* message) {
                std::lock_guard<std::mutex> lock(data_mutex_);
                error_ = message;
            };
            unsigned check = 0, sync_check = 0;
            const auto forced = [](const char* phase) {
                const auto* value = std::getenv("MARAUDER_TEST_PCAP_FAILURE");
                return value && std::string(value) == phase;
            };
            while (!stop_) {
                pollfd ready{socket, POLLIN, 0};
                const int result = poll(&ready, 1, 150);
                if (result < 0) { if (errno == EINTR) continue; fail("PCAP socket failed"); break; }
                if (result == 0) continue;
                if (ready.revents & (POLLERR | POLLHUP | POLLNVAL)) { fail("PCAP socket closed"); break; }
                if (!(ready.revents & POLLIN)) continue;
                const auto count = read(socket, buffer.data(), buffer.size());
                if (count <= 0) { fail("PCAP read failed"); break; }
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    HandshakeObservation handshake_frame;
                    if (filter_.scope == Scope::Handshake) {
                        handshake_frame = inspect_handshake_packet(buffer.data(), static_cast<std::size_t>(count), filter_);
                        if (handshake_frame.kind == HandshakePacket::Ignore) continue;
                    } else if (!matches_packet(buffer.data(), static_cast<std::size_t>(count), filter_)) continue;
                    const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    if (forced("write") || !writer.append(buffer.data(), static_cast<std::size_t>(count), static_cast<std::uint64_t>(stamp)))
                        { error_ = "PCAP write failed"; break; }
                    ++frames_;
                    if (handshake_frame.kind == HandshakePacket::Beacon) ++beacons_;
                    else if (handshake_frame.kind == HandshakePacket::Eapol) {
                        ++eapol_frames_;
                        if (handshake_frame.pmkid) {
                            ++pmkid_frames_;
                        }
                        auto& station = handshake_stations_[handshake_frame.station];
                        station.seen_mask |= 1u << (handshake_frame.evidence.message - 1);
                        station.pmkid_seen |= handshake_frame.pmkid;
                        station.coherence.observe(handshake_frame);
                        if (!handshake_target_.complete && station.coherence.complete()) {
                            handshake_target_.complete = true;
                            handshake_target_.completion_station = handshake_frame.station;
                            handshake_target_.completion_epoch = handshake_frame.station == handshake_target_.station ?
                                handshake_target_.epoch : 0;
                        }
                    }
                }
                if (++sync_check >= 1024) {
                    sync_check = 0;
                    if (!writer.flush()) { fail("PCAP write failed"); break; }
                }
                if (++check >= 64) {
                    check = 0;
                    std::error_code space_error;
                    const auto available = std::filesystem::space(root, space_error).available;
                    if (space_error || available < (static_cast<std::uint64_t>(reserve_mib) + 4) * 1048576ULL)
                        { fail("Storage reserve reached"); break; }
                }
            }
            bool finalize_ok;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                finalize_ok = error_.empty();
            }
            if (finalize_ok && (forced("flush") || !writer.flush())) { fail("PCAP finalization failed"); finalize_ok = false; }
            if (finalize_ok) {
                const int staged = open(temporary.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
                if (staged < 0 || forced("fsync") || fsync(staged) != 0) { fail("PCAP durable sync failed"); finalize_ok = false; }
                if (staged >= 0) close(staged);
            }
            if (!writer.close() || forced("close")) { fail("PCAP close failed"); finalize_ok = false; }
            auto committed_path = final_path;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                if (filter_.scope == Scope::Handshake && handshake_target_.complete) {
                    committed_path = root / ("handshake_complete_" + final_path.filename().string().substr(10));
                    std::error_code collision;
                    if (std::filesystem::exists(committed_path, collision) || collision) committed_path = final_path;
                }
            }
            bool committed = false;
            if (finalize_ok && !forced("rename")) {
                if (::link(temporary.c_str(), committed_path.c_str()) != 0) {
                    fail("PCAP commit failed"); finalize_ok = false;
                } else {
                    committed = true;
                    if (::unlink(temporary.c_str()) != 0) { fail("PCAP commit failed"); finalize_ok = false; }
                }
            } else if (finalize_ok) { fail("PCAP commit failed"); finalize_ok = false; }
            if (finalize_ok) {
                const int parent = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (parent < 0 || forced("dirsync") || fsync(parent) != 0) { fail("PCAP directory sync failed"); finalize_ok = false; }
                if (parent >= 0) close(parent);
            }
            if (!finalize_ok) {
                std::error_code remove_error;
                std::filesystem::remove(temporary, remove_error);
                if (committed) std::filesystem::remove(committed_path, remove_error);
                const int parent = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (parent >= 0) { (void)fsync(parent); close(parent); }
            }
            close(socket);
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                failed_ = !finalize_ok || !error_.empty();
                if (!failed_) path_ = committed_path.string();
                stop_result_ = {!failed_, failed_ ? std::string{} : committed_path.string(),
                                failed_ ? error_ : std::string{}, frames_.load()};
            }
            active_ = false;
        });
    } catch (const std::system_error&) {
        active_ = false;
        (void)writer.close();
        std::error_code remove_error;
        std::filesystem::remove(temporary, remove_error);
        close(socket);
        return "Cannot start PCAP writer";
    }
    return {};
#else
    (void)socket; (void)reserve_mib;
    return "Capture available on Cardputer only";
#endif
}

std::string Capture::stop() {
    const auto result = finalize();
    return result.ok ? result.path : std::string{};
}

StopResult Capture::finalize() {
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    active_ = false;
    std::lock_guard<std::mutex> lock(data_mutex_);
    if (stop_result_.ok || !stop_result_.error.empty()) return stop_result_;
    if (!error_.empty()) return {false, {}, error_, frames_.load()};
    return {false, {}, "Capture was not finalized", frames_.load()};
}

std::string Capture::take_error() {
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    if (!failed_.exchange(false)) return {};
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lock(data_mutex_);
    return error_;
}

void Capture::reset_summary() {
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    if (active_ || thread_.joinable() || failed_) return;
    std::lock_guard<std::mutex> lock(data_mutex_);
    path_.clear(); temporary_path_.clear(); filter_ = {}; stop_result_ = {};
    handshake_target_ = {};
    handshake_stations_.clear();
    frames_ = beacons_ = eapol_frames_ = pmkid_frames_ = 0;
    error_.clear();
    failed_ = false;
}

} // namespace platform::pcap
