// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_receipts.h"
#include "gps_log.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <utility>

#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace platform::cluster {
namespace {
constexpr std::size_t RecordSize = 40;
constexpr std::size_t Slots = 8192;
constexpr std::size_t RestoreLimit = 4096;

bool terminal(Delivery::Status status) {
    return status == Delivery::Status::Persisted ||
           status == Delivery::Status::SuppressedObservation ||
           status == Delivery::Status::RejectedGeofence ||
           status == Delivery::Status::RejectedInvalid;
}

uint32_t crc32(const uint8_t* data, std::size_t size) {
    uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
    }
    return ~crc;
}

std::string key(const DurableReceipt& item) {
    std::string result(reinterpret_cast<const char*>(item.source.data()), item.source.size());
    uint8_t id[12]{};
    Delivery::put(id, item.id.session, 8);
    Delivery::put(id + 8, item.id.sequence, 4);
    result.append(reinterpret_cast<const char*>(id), sizeof(id));
    return result;
}

std::array<uint8_t, RecordSize> encode(const DurableReceipt& item, uint64_t generation) {
    std::array<uint8_t, RecordSize> bytes{};
    std::copy_n("C5RC", 4, bytes.data());
    bytes[4] = 1;
    bytes[5] = static_cast<uint8_t>(item.status);
    std::copy(item.source.begin(), item.source.end(), bytes.begin() + 6);
    Delivery::put(bytes.data() + 12, item.id.session, 8);
    Delivery::put(bytes.data() + 20, item.id.sequence, 4);
    Delivery::put(bytes.data() + 24, generation, 8);
    Delivery::put(bytes.data() + 36, crc32(bytes.data(), 36), 4);
    return bytes;
}

bool decode(const uint8_t* bytes, DurableReceipt& item, uint64_t& generation) {
    if (std::string(reinterpret_cast<const char*>(bytes), 4) != "C5RC" ||
        bytes[4] != 1 || bytes[32] || bytes[33] || bytes[34] || bytes[35] ||
        crc32(bytes, 36) != Delivery::get(bytes + 36, 4)) return false;
    item.status = static_cast<Delivery::Status>(bytes[5]);
    item.id = {Delivery::get(bytes + 12, 8),
               static_cast<uint32_t>(Delivery::get(bytes + 20, 4))};
    generation = Delivery::get(bytes + 24, 8);
    if (!terminal(item.status) || !item.id.session || !item.id.sequence || !generation) return false;
    std::copy_n(bytes + 6, 6, item.source.begin());
    return true;
}
} // namespace

ReceiptStore::~ReceiptStore() { close(); }

void ReceiptStore::close() {
#if defined(__linux__)
    if (fd_ >= 0) ::close(fd_);
#endif
    fd_ = -1;
    generation_ = 1;
}

bool ReceiptStore::open(std::vector<DurableReceipt>& restored) {
    close();
    restored.clear();
#if defined(__linux__)
    const auto root = gps::Log::directory();
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) return false;
    const auto path = root / "cluster-receipts.bin";
    const bool new_file = !std::filesystem::exists(path, ec);
    if (ec) return false;
    fd_ = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd_ < 0) return false;
    if (::fchmod(fd_, 0600) != 0) { close(); return false; }
    if (new_file) {
        const int directory = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (directory < 0) { close(); return false; }
        const bool durable = ::fsync(directory) == 0;
        ::close(directory);
        if (!durable) { close(); return false; }
    }
    struct stat info{};
    if (::fstat(fd_, &info) != 0 || info.st_size < 0 ||
        static_cast<uint64_t>(info.st_size) > Slots * RecordSize) {
        close(); return false;
    }
    std::vector<std::pair<uint64_t, DurableReceipt>> ordered;
    const auto record_count = static_cast<std::size_t>(info.st_size) / RecordSize;
    for (std::size_t slot = 0; slot < record_count; ++slot) {
        const off_t offset = static_cast<off_t>(slot * RecordSize);
        std::array<uint8_t, RecordSize> bytes{};
        if (::pread(fd_, bytes.data(), bytes.size(), offset) != static_cast<ssize_t>(bytes.size())) {
            close(); restored.clear(); return false;
        }
        DurableReceipt item;
        uint64_t generation{};
        if (!decode(bytes.data(), item, generation) || generation == UINT64_MAX)
            continue; // Torn or exhausted slot is not a receipt.
        ordered.emplace_back(generation, item);
        generation_ = std::max(generation_, generation + 1);
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });
    std::unordered_set<std::string> seen;
    for (const auto& entry : ordered) {
        if (!seen.insert(key(entry.second)).second) continue;
        restored.push_back(entry.second);
        if (restored.size() == RestoreLimit) break;
    }
    std::reverse(restored.begin(), restored.end());
    return true;
#else
    return false;
#endif
}

bool ReceiptStore::append(const DurableReceipt& receipt) {
#if defined(__linux__)
    if (fd_ < 0 || !terminal(receipt.status) || !receipt.id.session ||
        !receipt.id.sequence || !generation_ || generation_ == UINT64_MAX) return false;
    const auto bytes = encode(receipt, generation_);
    const off_t offset = static_cast<off_t>((generation_ - 1) % Slots * RecordSize);
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto written = ::pwrite(fd_, bytes.data() + done, bytes.size() - done,
                                      offset + static_cast<off_t>(done));
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        done += static_cast<std::size_t>(written);
    }
    if (::fsync(fd_) != 0) return false;
    ++generation_;
    return true;
#else
    (void)receipt;
    return false;
#endif
}

} // namespace platform::cluster
