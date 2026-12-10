// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_pn.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace platform::cluster {
namespace {
constexpr uint64_t Limit = uint64_t{1} << 48;
constexpr std::array<uint8_t, 4> Magic{{'C', 'P', 'N', '1'}};

bool read_exact(int fd, uint8_t* bytes, std::size_t size) {
    for (std::size_t done = 0; done < size;) {
        const auto count = read(fd, bytes + done, size - done);
        if (count <= 0) return false;
        done += static_cast<std::size_t>(count);
    }
    return true;
}
bool write_exact(int fd, const uint8_t* bytes, std::size_t size) {
    for (std::size_t done = 0; done < size;) {
        const auto count = write(fd, bytes + done, size - done);
        if (count <= 0) return false;
        done += static_cast<std::size_t>(count);
    }
    return true;
}
uint64_t wall_seed() {
    const auto seconds = std::time(nullptr);
    return seconds > 0 ? static_cast<uint64_t>(seconds) << 16 : 0;
}
} // namespace

PacketNumbers::PacketNumbers(std::filesystem::path path, uint64_t block)
    : path_(std::move(path)), block_(block) {}

bool PacketNumbers::reserve() {
    if (path_.empty() || !block_ || block_ >= Limit) return false;
    std::error_code error;
    std::filesystem::create_directories(path_.parent_path(), error);
    if (error) return false;
    const auto lock_path = path_.string() + ".lock";
    const int lock = open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0) return false;
    struct stat info{};
    if (fstat(lock, &info) != 0 || !S_ISREG(info.st_mode) || flock(lock, LOCK_EX) != 0) {
        close(lock); return false;
    }
    uint64_t prior = 0;
    const int input = open(path_.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (input >= 0) {
        std::array<uint8_t, 12> bytes{};
        uint8_t extra{};
        const bool valid = fstat(input, &info) == 0 && S_ISREG(info.st_mode) &&
                           info.st_size == static_cast<off_t>(bytes.size()) &&
                           read_exact(input, bytes.data(), bytes.size()) &&
                           read(input, &extra, 1) == 0 &&
                           std::equal(Magic.begin(), Magic.end(), bytes.begin());
        close(input);
        if (!valid) { close(lock); return false; }
        for (unsigned i = 0; i < 8; ++i) prior |= uint64_t(bytes[4 + i]) << (8 * i);
    } else if (errno != ENOENT) { close(lock); return false; }
    const uint64_t start = std::max(prior, wall_seed());
    if (start == 0 || start >= Limit || block_ > Limit - start) {
        close(lock); return false;
    }
    const uint64_t highwater = start + block_;
    std::array<uint8_t, 12> bytes{};
    std::copy(Magic.begin(), Magic.end(), bytes.begin());
    for (unsigned i = 0; i < 8; ++i) bytes[4 + i] = static_cast<uint8_t>(highwater >> (8 * i));
    auto temp = path_.string() + ".XXXXXX";
    const int output = mkstemp(temp.data());
    if (output < 0) { close(lock); return false; }
    bool okay = write_exact(output, bytes.data(), bytes.size()) && fsync(output) == 0;
    okay = close(output) == 0 && okay;
    if (okay) okay = rename(temp.c_str(), path_.c_str()) == 0;
    if (!okay) unlink(temp.c_str());
    if (okay) {
        const int directory = open(path_.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        okay = directory >= 0 && fsync(directory) == 0;
        if (directory >= 0) close(directory);
    }
    close(lock);
    if (!okay) return false;
    current_ = start;
    end_ = highwater;
    return true;
}

uint64_t PacketNumbers::next() {
    if (current_ >= end_ && !reserve()) return 0;
    return current_++;
}

} // namespace platform::cluster
