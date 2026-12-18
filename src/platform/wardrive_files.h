// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <cstdint>
#include <atomic>
#include <string>
#include <vector>

namespace platform::wardrive {
struct FileInfo {
    std::string name, modified, wigle{"Not uploaded"}, wdg{"Not uploaded"};
    std::uintmax_t bytes{};
    bool eligible{};
};
struct Progress {
    std::atomic<std::uint64_t> sent{0}, total{0};
    std::atomic<int> phase{0}; // Preparing, sending, awaiting response, queued job.
    std::atomic<std::int64_t> phase_started_ms{0};
    std::atomic<bool> cancel{false};
};
struct Result { bool ok{}; std::string message; };
struct AccountStats {
    bool ok{};
    std::string message;
    std::uint64_t rank{}, month_rank{}, wifi{}, bluetooth{}, total{}, extra1{}, extra2{};
};
std::vector<FileInfo> list_files();
bool erase(const std::string& name, std::string& error);
Result upload(const std::string& name, const std::string& service, Progress* progress = nullptr);
Result check_credentials(const std::string& service);
AccountStats fetch_account_stats(const std::string& service, Progress* progress = nullptr);
}
