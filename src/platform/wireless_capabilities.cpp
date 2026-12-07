/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include "wireless_capabilities.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <sstream>
#include <filesystem>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace platform::wireless {
namespace {

std::string trim(std::string value) {
    const auto not_space = [](unsigned char ch) { return std::isspace(ch) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

bool safe_phy_name(const std::string& value) {
    return !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.';
    });
}

std::string iw_binary() {
    for (const auto* path : {"/usr/sbin/iw", "/usr/bin/iw", "/sbin/iw", "/bin/iw"}) {
        if (std::filesystem::is_regular_file(path)) return path;
    }
    return {};
}

struct CommandResult {
    bool ok{};
    std::string output;
    std::string error;
};

constexpr std::size_t kMaxIwOutput = 256 * 1024;

struct ChildOwnership {
    bool owned{true};
    bool exited{};
    bool reaped{};
};

enum class ChildObservation { Alive, Exited, Lost };

ChildObservation observe_child_until(pid_t child, ChildOwnership& ownership,
                                     std::chrono::steady_clock::time_point deadline) {
    if (!ownership.owned) return ChildObservation::Lost;
    if (ownership.exited) return ChildObservation::Exited;
    for (;;) {
        siginfo_t info{};
        const auto observed = waitid(P_PID, static_cast<id_t>(child), &info,
                                     WEXITED | WNOHANG | WNOWAIT);
        if (observed == 0 && info.si_pid == child) {
            ownership.exited = true; // Deliberately retain the zombie/PID/PGID.
            return ChildObservation::Exited;
        }
        if (observed < 0 && errno == ECHILD) {
            ownership.owned = false;
            return ChildObservation::Lost;
        }
        if (observed < 0 && errno != EINTR) {
            ownership.owned = false; // Cannot safely prove numeric ownership.
            return ChildObservation::Lost;
        }
        if (std::chrono::steady_clock::now() >= deadline) return ChildObservation::Alive;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

pid_t reap_child_until(pid_t child, int& status, ChildOwnership& ownership,
                       std::chrono::steady_clock::time_point deadline) {
    if (!ownership.owned) return ownership.reaped ? child : -1;
    for (;;) {
        const auto waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            ownership.owned = false;
            ownership.reaped = true;
            return waited;
        }
        if (waited < 0 && errno == ECHILD) { ownership.owned = false; return waited; }
        if (waited < 0 && errno != EINTR) return waited;
        if (std::chrono::steady_clock::now() >= deadline) return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void signal_child_group(pid_t child, int signal, ChildOwnership& ownership,
                        BoundedProbeTestPeer* peer) {
    if (!ownership.owned) {
        if (peer) ++peer->group_signals_after_ownership_loss;
        return;
    }
    const int group_result = peer && peer->fail_group_signal ? -1 : kill(-child, signal);
    if (group_result == 0) return;
    // A group setup race permits direct-PID fallback only after waitid proves
    // this is still our live, unreaped child. Never signal a potentially reused
    // PID after the owned child has been reaped or ECHILD was observed.
    const auto observed = observe_child_until(child, ownership,
        std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
    if (observed != ChildObservation::Alive) return;
    if (!ownership.owned) {
        if (peer) ++peer->direct_signals_after_ownership_loss;
        return;
    }
    if (peer) {
        if (signal == SIGTERM) ++peer->direct_term_signals;
        if (signal == SIGKILL) ++peer->direct_kill_signals;
    }
    (void)kill(child, signal);
}

CommandResult run_iw_phy_bounded(const std::string& binary, const std::string& phy_name,
                                 BoundedProbeTestPeer* peer = nullptr) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) return {};
    const auto flags = fcntl(pipe_fds[0], F_GETFL, 0);
    if (flags < 0 || fcntl(pipe_fds[0], F_SETFL, flags | O_NONBLOCK) < 0) {
        close(pipe_fds[0]); close(pipe_fds[1]); return {};
    }
    const auto child = fork();
    if (child < 0) { close(pipe_fds[0]); close(pipe_fds[1]); return {}; }
    if (child == 0) {
        setpgid(0, 0);
        dup2(pipe_fds[1], STDOUT_FILENO);
        dup2(pipe_fds[1], STDERR_FILENO);
        close(pipe_fds[0]); close(pipe_fds[1]);
        execl(binary.c_str(), binary.c_str(), "phy", phy_name.c_str(), "info", nullptr);
        _exit(127);
    }
    (void)setpgid(child, child);
    close(pipe_fds[1]);
    CommandResult result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    bool eof{};
    bool overflow{};
    bool io_error{};
    while (!eof && !overflow && !io_error) {
        if (std::chrono::steady_clock::now() >= deadline) break;
        char buffer[4096];
        for (;;) {
            if (std::chrono::steady_clock::now() >= deadline) break;
            const auto count = read(pipe_fds[0], buffer, sizeof(buffer));
            if (count > 0) {
                const auto bytes = static_cast<std::size_t>(count);
                const auto remaining = kMaxIwOutput - result.output.size();
                result.output.append(buffer, std::min(bytes, remaining));
                if (bytes > remaining) { overflow = true; break; }
                continue;
            }
            if (count == 0) { eof = true; break; }
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) io_error = true;
            break;
        }
        if (eof || overflow || io_error || std::chrono::steady_clock::now() >= deadline) break;
        pollfd ready{pipe_fds[0], POLLIN | POLLHUP | POLLERR, 0};
        int polled = 0;
        for (;;) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            polled = poll(&ready, 1, static_cast<int>(std::max<std::int64_t>(1, remaining)));
            if (polled < 0 && errno == EINTR) continue;
            break;
        }
        if (polled < 0 && errno != EINTR) io_error = true;
        if (polled == 0) break;
    }
    close(pipe_fds[0]);
    const bool timed_out = !eof && !overflow && !io_error;
    int status{};
    ChildOwnership ownership;
    const bool forced_cleanup = timed_out || overflow || io_error;
    auto observed = observe_child_until(child, ownership, std::chrono::steady_clock::now() +
        std::chrono::milliseconds(forced_cleanup ? 0 : 100));
    if ((forced_cleanup || observed == ChildObservation::Alive) && ownership.owned) {
        signal_child_group(child, SIGTERM, ownership, peer);
        observed = observe_child_until(child, ownership,
            std::chrono::steady_clock::now() + std::chrono::milliseconds(150));
        // Keep the direct child unreaped (including as a zombie) until group
        // escalation is complete, so neither its PID nor PGID can be reused.
        if (ownership.owned) signal_child_group(child, SIGKILL, ownership, peer);
        if (observed == ChildObservation::Alive && ownership.owned)
            observed = observe_child_until(child, ownership,
                std::chrono::steady_clock::now() + std::chrono::milliseconds(500));
    }
    // No numeric child/group signal is permitted after this single reap phase.
    const auto waited = reap_child_until(child, status, ownership,
        std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
    if (overflow) result.error = "PHY query output exceeded 256 KiB; radio unchanged";
    else if (timed_out) result.error = "PHY query timed out; radio unchanged";
    else if (io_error) result.error = "PHY query read failed; radio unchanged";
    else if (waited != child) result.error = "PHY query cleanup failed; radio unchanged";
    else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        result.error = "PHY query failed; radio unchanged";
    result.ok = result.error.empty() && eof && waited == child;
    return result;
}

} // namespace

std::string frequency_bands(const std::string& info) {
    struct Band { int low, high; const char* name; bool seen; };
    Band bands[] = {{750, 999, "Sub-1", false}, {2400, 2500, "2.4", false},
                    {4900, 5924, "5", false}, {5925, 7125, "6", false},
                    {57000, 71000, "60", false}};
    std::istringstream lines(info);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream fields(line);
        std::string star, unit;
        double frequency;
        if (!(fields >> star >> frequency >> unit) || star != "*" || unit != "MHz") continue;
        for (auto& band : bands)
            if (frequency >= band.low && frequency <= band.high) band.seen = true;
    }
    std::string result;
    for (const auto& band : bands) {
        if (!band.seen) continue;
        if (!result.empty()) result += " / ";
        result += band.name;
    }
    return result.empty() ? result : result + " GHz";
}

CapabilityState monitor_mode_from_iw_phy_info(std::string_view output) {
    bool in_modes = false;
    bool saw_mode = false;
    std::size_t offset = 0;
    while (offset <= output.size()) {
        const auto end = output.find('\n', offset);
        const auto length = end == std::string_view::npos ? output.size() - offset : end - offset;
        auto line = trim(std::string(output.substr(offset, length)));
        if (!in_modes) {
            in_modes = line == "Supported interface modes:";
        } else if (!line.empty() && line.front() == '*') {
            saw_mode = true;
            if (trim(line.substr(1)) == "monitor") return CapabilityState::Supported;
        } else if (!line.empty()) {
            return saw_mode ? CapabilityState::Unsupported : CapabilityState::Unknown;
        }
        if (end == std::string_view::npos) break;
        offset = end + 1;
    }
    return in_modes && saw_mode ? CapabilityState::Unsupported : CapabilityState::Unknown;
}

MonitorModeProbe probe_monitor_mode(const std::string& phy_name) {
    if (!safe_phy_name(phy_name))
        return {CapabilityState::Unknown, "PHY query unavailable; radio unchanged"};
    const auto binary = iw_binary();
    if (binary.empty()) return {CapabilityState::Unknown, "iw unavailable; radio unchanged"};
    return probe_monitor_mode_with_binary(phy_name, binary);
}

namespace {
MonitorModeProbe probe_monitor_mode_with_binary_impl(const std::string& phy_name,
                                                      const std::string& binary,
                                                      BoundedProbeTestPeer* peer) {
    if (!safe_phy_name(phy_name) || binary.empty())
        return {CapabilityState::Unknown, "PHY query unavailable; radio unchanged"};
    auto command = run_iw_phy_bounded(binary, phy_name, peer);
    if (!command.ok) return {CapabilityState::Unknown,
        command.error.empty() ? "PHY query failed; radio unchanged" : command.error};
    auto& output = command.output;

    std::vector<unsigned> frequencies;
    std::istringstream lines(output);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream fields(line);
        std::string star, unit;
        double mhz;
        if (fields >> star >> mhz >> unit && star == "*" && unit == "MHz" &&
            line.find("(disabled)") == std::string::npos && mhz > 0 && mhz <= 71000 &&
            mhz == static_cast<unsigned>(mhz))
            frequencies.push_back(static_cast<unsigned>(mhz));
    }
    std::sort(frequencies.begin(), frequencies.end());
    frequencies.erase(std::unique(frequencies.begin(), frequencies.end()), frequencies.end());
    const auto state = monitor_mode_from_iw_phy_info(output);
    if (state == CapabilityState::Supported)
        return {state, "Kernel advertises monitor mode", frequency_bands(output), frequencies};
    if (state == CapabilityState::Unsupported)
        return {state, "Kernel lacks monitor mode", frequency_bands(output), frequencies};
    return {state, "PHY modes unknown; radio unchanged", frequency_bands(output), frequencies};
}
} // namespace

MonitorModeProbe probe_monitor_mode_with_binary(const std::string& phy_name,
                                                const std::string& binary) {
    return probe_monitor_mode_with_binary_impl(phy_name, binary, nullptr);
}

MonitorModeProbe probe_monitor_mode_with_binary_for_test(const std::string& phy_name,
    const std::string& binary, BoundedProbeTestPeer& peer) {
    return probe_monitor_mode_with_binary_impl(phy_name, binary, &peer);
}

} // namespace platform::wireless
