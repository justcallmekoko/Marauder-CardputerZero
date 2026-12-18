// SPDX-License-Identifier: AGPL-3.0-only
#include "wardrive_files.h"
#include "gps_log.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#if defined(__linux__) && !USE_DESKTOP
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace platform::wardrive {
namespace {
namespace fs = std::filesystem;
bool safe_name(const std::string& name) {
    return name.size() > 14 && name.rfind("wardrive_", 0) == 0 &&
           name.substr(name.size() - 4) == ".csv" &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == std::string::npos;
}
fs::path path_for(const std::string& name) { return platform::gps::Log::directory() / name; }
std::time_t modified_time(const fs::file_time_type& time) {
    const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        time - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return std::chrono::system_clock::to_time_t(system);
}
}

std::vector<FileInfo> list_files() {
    std::vector<FileInfo> files;
    std::error_code ec;
    const auto root = platform::gps::Log::directory();
    if (!fs::exists(root, ec)) return files;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!safe_name(name) || !it->is_regular_file(ec) || it->is_symlink(ec)) continue;
        FileInfo item;
        item.name = name;
        item.bytes = it->file_size(ec);
        {
            std::ifstream log(it->path());
            std::string header, first_row;
            item.eligible = static_cast<bool>(std::getline(log, header) &&
                                               std::getline(log, first_row) && !first_row.empty());
        }
        const auto when = it->last_write_time(ec);
        if (ec) { ec.clear(); continue; }
        const auto stamp = modified_time(when);
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &stamp);
#else
        localtime_r(&stamp, &tm);
#endif
        char buffer[24]{};
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &tm);
        item.modified = buffer;
        std::ifstream status(it->path().string() + ".upload");
        std::uintmax_t size{};
        std::time_t time{};
        std::string wigle, wdg;
        status >> size >> time >> wigle >> wdg;
        if (status && size == item.bytes && std::abs(std::difftime(time, stamp)) <= 1) {
            if (wigle == "uploaded" || wigle == "accepted") item.wigle = wigle == "uploaded" ? "Uploaded" : "Queued";
            if (wdg == "uploaded" || wdg == "accepted") item.wdg = wdg == "uploaded" ? "Uploaded" : "Queued";
            if (wigle == "failed") item.wigle = "Failed";
            if (wdg == "failed") item.wdg = "Failed";
        }
        files.push_back(std::move(item));
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.name > b.name; });
    return files;
}

bool erase(const std::string& name, std::string& error) {
    if (!safe_name(name)) { error = "Invalid log name"; return false; }
    const auto path = path_for(name);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::is_symlink(path, ec) || !fs::remove(path, ec) || ec) {
        error = "Could not delete log"; return false;
    }
    fs::remove(path.string() + ".upload", ec);
    error.clear();
    return true;
}

namespace {
Result run_helper(const std::string& path, const std::string& service, Progress* progress,
                  std::chrono::seconds timeout = std::chrono::minutes(7)) {
#if defined(__linux__) && !USE_DESKTOP
    if (progress && progress->cancel) return {false, path == "--stats" ? "Stats request cancelled" : "Upload cancelled"};
    int output[2];
    if (pipe2(output, O_CLOEXEC) != 0) return {false, "Network check unavailable"};
    const pid_t child = fork();
    if (child == 0) {
        close(output[0]);
        dup2(output[1], STDOUT_FILENO);
        dup2(output[1], STDERR_FILENO);
        close(output[1]);
        execl("/usr/bin/python3", "python3", "-I", "/usr/lib/marauder/wardrive-upload",
              path.c_str(), service.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    close(output[1]);
    if (child < 0) { close(output[0]); return {false, "Network check unavailable"}; }
    std::string message, pending;
    bool timed_out = false, cancelled = false;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (progress && progress->cancel) {
            cancelled = true;
            kill(child, SIGTERM);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            kill(child, SIGTERM);
            break;
        }
        pollfd ready{output[0], POLLIN, 0};
        const auto available = poll(&ready, 1, 1000);
        if (available < 0) { if (errno == EINTR) continue; break; }
        if (!available) continue;
        char buffer[512];
        const auto bytes = read(output[0], buffer, sizeof(buffer));
        if (bytes <= 0) break;
        pending.append(buffer, static_cast<std::size_t>(bytes));
        for (;;) {
            const auto end = pending.find('\n');
            if (end == std::string::npos) break;
            const auto line = pending.substr(0, end);
            pending.erase(0, end + 1);
            unsigned long long sent{}, total{};
            int phase{};
            if (progress && std::sscanf(line.c_str(), "PROGRESS %llu %llu", &sent, &total) == 2) {
                progress->sent = sent;
                progress->total = total;
            } else if (progress && std::sscanf(line.c_str(), "PHASE %d", &phase) == 1 && phase >= 0 && phase <= 3) {
                progress->phase_started_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                progress->phase = phase;
            } else if (line.rfind("PROGRESS ", 0) != 0 && line.rfind("PHASE ", 0) != 0)
                message = line.substr(0, 512);
        }
        if (pending.size() > 4096) pending.clear();
    }
    close(output[0]);
    int status{};
    if (timed_out || cancelled) {
        bool reaped = false;
        for (unsigned retry = 0; retry < 20; ++retry) {
            const auto result = waitpid(child, &status, WNOHANG);
            if (result == child || (result < 0 && errno == ECHILD)) { reaped = true; break; }
            if (result < 0 && errno != EINTR) break;
            (void)poll(nullptr, 0, 100);
        }
        if (!reaped) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        }
    } else {
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    }
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) message.pop_back();
    if (cancelled) return {false, path == "--stats" ? "Stats request cancelled" : "Upload cancelled"};
    if (timed_out) return {false, path == "--stats" ? "Stats request timed out" : "Upload timed out"};
    const bool okay = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    return {okay, message.empty() ? (okay ? "Completed" : "Request failed") : message.substr(0, 180)};
#else
    (void)path; (void)service; (void)progress;
    return {false, "Network checks require the Cardputer"};
#endif
}

}

Result upload(const std::string& name, const std::string& service, Progress* progress) {
    if (!safe_name(name) || (service != "wigle" && service != "wdg"))
        return {false, "Invalid upload request"};
    const auto path = path_for(name);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::is_symlink(path, ec)) return {false, "Log is missing"};
    return run_helper(path.string(), service, progress);
}

Result check_credentials(const std::string& service) {
    if (service != "wigle" && service != "wdg") return {false, "Invalid service"};
    return run_helper("--check", service, nullptr);
}

AccountStats fetch_account_stats(const std::string& service, Progress* progress) {
    if (service != "wigle" && service != "wdg") return {false, "Invalid service"};
    const auto result = run_helper("--stats", service, progress, std::chrono::seconds(25));
    if (!result.ok) return {false, result.message};
    AccountStats stats;
    std::istringstream stream(result.message);
    std::string prefix, extra;
    if (!(stream >> prefix >> stats.rank >> stats.month_rank >> stats.wifi >> stats.bluetooth >>
          stats.total >> stats.extra1 >> stats.extra2) || prefix != "STATS" || (stream >> extra))
        return {false, "Invalid account stats response"};
    stats.ok = true;
    return stats;
}
}
