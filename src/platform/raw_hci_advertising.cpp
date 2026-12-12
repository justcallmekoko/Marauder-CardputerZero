// SPDX-License-Identifier: AGPL-3.0-only
#include "raw_hci_advertising.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <utility>

#if defined(__linux__)
#include <cerrno>
#include <csignal>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#if !defined(USE_DESKTOP) || !USE_DESKTOP
#include <spawn.h>
extern char** environ;
#endif
#endif

namespace platform {
namespace {
bool canonical_unsigned(std::string_view value, unsigned& result) noexcept {
    if (value.empty() || (value.size() > 1 && value.front() == '0')) return false;
    unsigned parsed{};
    for (const char digit : value) {
        if (digit < '0' || digit > '9') return false;
        const auto part = static_cast<unsigned>(digit - '0');
        if (parsed > (std::numeric_limits<unsigned>::max() - part) / 10) return false;
        parsed = parsed * 10 + part;
    }
    result = parsed;
    return true;
}

bool upper_hex(std::string_view value, std::size_t minimum, std::size_t maximum) noexcept {
    if (value.size() < minimum || value.size() > maximum || value.size() % 2 != 0) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    });
}

bool address(std::string_view value) noexcept {
    if (value.size() != 17) return false;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (index % 3 == 2) {
            if (value[index] != ':') return false;
        } else if (!((value[index] >= '0' && value[index] <= '9') ||
                     (value[index] >= 'A' && value[index] <= 'F'))) {
            return false;
        }
    }
    return true;
}

bool safe_text(std::string_view value) noexcept {
    return !value.empty() && value.size() <= 96 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c < 127; });
}

std::string_view field(std::string_view& line) noexcept {
    const auto separator = line.find('\t');
    if (separator == std::string_view::npos) {
        const auto result = line;
        line = {};
        return result;
    }
    const auto result = line.substr(0, separator);
    line.remove_prefix(separator + 1);
    return result;
}

bool adapter_valid(const std::string& adapter) {
    return adapter.size() >= 4 && adapter.size() <= 6 && adapter.compare(0, 3, "hci") == 0 &&
        std::all_of(adapter.begin() + 3, adapter.end(),
                    [](unsigned char c) { return c >= '0' && c <= '9'; }) &&
        std::stoul(adapter.substr(3)) <= 255;
}

bool stable_id_valid(const std::string& value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
} // namespace

bool parse_raw_hci_update(std::string_view line, RawHciUpdate& update) noexcept {
    RawHciUpdate parsed;
    const auto type = field(line);
    if (type == "status") {
        const auto state = field(line);
        if (!line.empty() || (state != "Acquiring" && state != "Ready" && state != "Restoring")) return false;
        parsed.kind = RawHciUpdateKind::Status;
        parsed.message.assign(state);
    } else if (type == "progress") {
        const auto current = field(line);
        const auto total = field(line);
        const auto source = field(line);
        const auto payload = field(line);
        if (!line.empty() || !canonical_unsigned(current, parsed.current) ||
            !canonical_unsigned(total, parsed.total) || parsed.current < 1 || parsed.total < 1 ||
            parsed.total > 120 || parsed.current > parsed.total || !address(source) ||
            !upper_hex(payload, 2, 62)) return false;
        parsed.kind = RawHciUpdateKind::Progress;
        parsed.address.assign(source);
        parsed.payload.assign(payload);
    } else if (type == "done") {
        const auto rotations = field(line);
        const auto restoration = field(line);
        if (!line.empty() || !canonical_unsigned(rotations, parsed.current) || parsed.current > 120 ||
            restoration != "restored") return false;
        parsed.kind = RawHciUpdateKind::Done;
        parsed.restored = true;
    } else if (type == "error") {
        const auto phase = field(line);
        const auto restoration = field(line);
        const auto message = field(line);
        if (!line.empty() || !safe_text(message) ||
            (phase != "arguments" && phase != "identity" && phase != "ownership" &&
             phase != "state" && phase != "privilege" && phase != "protocol" &&
             phase != "hci" && phase != "restore" && phase != "internal") ||
            (restoration != "restored" && restoration != "failed") ||
            (phase == "restore") != (restoration == "failed")) return false;
        parsed.kind = RawHciUpdateKind::Error;
        parsed.phase.assign(phase);
        parsed.message.assign(message);
        parsed.restored = restoration == "restored";
    } else {
        return false;
    }
    update = std::move(parsed);
    return true;
}

std::string raw_hci_process_exit_message(bool terminal_reported, bool restored) {
    if (!terminal_reported)
        return "Raw HCI helper ended before restoration report; restoration not verified";
    if (restored) return {};
    // A validated error line is itself an explicit terminal restoration report.
    return {};
}

BluetoothRawHciSession::~BluetoothRawHciSession() {
    stop();
#if defined(__linux__) && (!defined(USE_DESKTOP) || !USE_DESKTOP)
    const auto destructor_deadline = std::chrono::steady_clock::now() + kRawHciCleanupTimeout;
    while (child_ > 0 && std::chrono::steady_clock::now() < destructor_deadline) {
        (void)poll();
        usleep(20000);
    }
    if (child_ > 0) {
        (void)kill(child_, SIGKILL);
        int status{};
        while (waitpid(child_, &status, 0) < 0 && errno == EINTR) {}
    }
#endif
    finish();
}

void BluetoothRawHciSession::finish() noexcept {
#if defined(__linux__)
    if (socket_ >= 0) close(socket_);
#endif
    socket_ = child_ = -1;
    ready_ = stopping_ = term_sent_ = kill_sent_ = false;
    protocol_failed_ = ready_timeout_reported_ = duration_timeout_reported_ = false;
    requested_seconds_ = 0;
    pending_.clear();
    adapter_lease_.release();
}

void BluetoothRawHciSession::stop() {
#if defined(__linux__) && (!defined(USE_DESKTOP) || !USE_DESKTOP)
    if (!stopping_ && child_ > 0) {
        stopping_ = true;
        stop_started_ = std::chrono::steady_clock::now();
        const auto cleanup_deadline = stop_started_ + kRawHciCleanupTimeout;
        if (absolute_deadline_ == std::chrono::steady_clock::time_point{} ||
            cleanup_deadline < absolute_deadline_) absolute_deadline_ = cleanup_deadline;
        if (socket_ >= 0) (void)shutdown(socket_, SHUT_WR);
    }
#else
    finish();
#endif
}

bool BluetoothRawHciSession::start_apple_juice(
    const std::string& adapter, const std::string& stable_id, std::uint64_t seed,
    unsigned seconds, unsigned rotations, unsigned interval_ms) {
    stop();
    if (socket_ >= 0 || child_ > 0 || !adapter_valid(adapter) || !stable_id_valid(stable_id) ||
        seed == 0 || seconds < 1 || seconds > 60 || rotations < 1 || rotations > 120 ||
        interval_ms < 250 || interval_ms > 30000) return false;
    if (!adapter_lease_.acquire(stable_id)) return false;
#if defined(__linux__) && (!defined(USE_DESKTOP) || !USE_DESKTOP)
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) {
        adapter_lease_.release();
        return false;
    }
    const auto seed_text = std::to_string(seed);
    const auto seconds_text = std::to_string(seconds);
    const auto rotations_text = std::to_string(rotations);
    const auto interval_text = std::to_string(interval_ms);
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (!error) error = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
    if (!error) error = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    char sudo[] = "/usr/bin/sudo";
    char no_prompt[] = "-n";
    char helper[] = "/usr/lib/marauder/raw-hci-advertise-session";
    char profile[] = "apple-juice";
    char* arguments[] = {sudo, no_prompt, helper, profile, const_cast<char*>(adapter.c_str()),
        const_cast<char*>(stable_id.c_str()), const_cast<char*>(seed_text.c_str()),
        const_cast<char*>(seconds_text.c_str()), const_cast<char*>(rotations_text.c_str()),
        const_cast<char*>(interval_text.c_str()), nullptr};
    if (!error) error = posix_spawn(&child_, sudo, &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (error) { close(ends[0]); child_ = -1; adapter_lease_.release(); return false; }
    socket_ = ends[0];
    ready_ = stopping_ = term_sent_ = kill_sent_ = protocol_failed_ = restored_ = false;
    terminal_reported_ = ready_timeout_reported_ = duration_timeout_reported_ = false;
    requested_seconds_ = seconds;
    started_ = std::chrono::steady_clock::now();
    ready_deadline_ = started_ + kRawHciReadyTimeout;
    // The helper's duration bounds rotation work. Its verified cleanup report may
    // legitimately arrive afterward, so the parent includes the same conservative
    // cleanup allowance before initiating an expected stop.
    duration_deadline_ = ready_deadline_ + std::chrono::seconds(seconds) + kRawHciCleanupTimeout;
    absolute_deadline_ = duration_deadline_ + kRawHciCleanupTimeout;
    pending_.clear();
    return true;
#else
    adapter_lease_.release();
    return false;
#endif
}

RawHciPollResult BluetoothRawHciSession::poll() {
#if defined(__linux__) && (!defined(USE_DESKTOP) || !USE_DESKTOP)
    RawHciPollResult result;
    if (socket_ >= 0) {
        char buffer[512];
        for (int reads = 0; reads < 8; ++reads) {
            const auto count = recv(socket_, buffer, sizeof(buffer), MSG_DONTWAIT);
            if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) {
                if (terminal_reported_ && !pending_.empty() && !protocol_failed_) {
                    protocol_failed_ = true;
                    restored_ = false;
                    result = {RawHciPollKind::Failure, "Raw HCI helper sent bytes after its terminal report"};
                }
                if (!stopping_) {
                    if ((!terminal_reported_ || protocol_failed_) && result.empty()) {
                        result = {RawHciPollKind::Failure, count == 0 ?
                            "Raw HCI helper output closed; restoration not verified" :
                            "Raw HCI helper output failed; restoration not verified"};
                    }
                    stop();
                }
                break;
            }
            pending_.append(buffer, static_cast<std::size_t>(count));
            if (pending_.size() > 4096) {
                protocol_failed_ = true;
                restored_ = false;
                result = {RawHciPollKind::Failure, "Raw HCI helper protocol overflow"};
                stop();
                break;
            }
            std::size_t end;
            while ((end = pending_.find('\n')) != std::string::npos) {
                const auto line = pending_.substr(0, end);
                pending_.erase(0, end + 1);
                if (protocol_failed_) continue;
                if (terminal_reported_) {
                    protocol_failed_ = true;
                    restored_ = false;
                    result = {RawHciPollKind::Failure, "Raw HCI helper sent a frame after its terminal report"};
                    stop();
                    continue;
                }
                RawHciUpdate update;
                if (!parse_raw_hci_update(line, update)) {
                    protocol_failed_ = true;
                    restored_ = false;
                    result = {RawHciPollKind::Failure, "Raw HCI helper protocol error"};
                    stop();
                    continue;
                }
                switch (update.kind) {
                    case RawHciUpdateKind::Status:
                        if (update.message == "Ready") {
                            ready_ = true;
                            const auto requested_end = std::chrono::steady_clock::now() +
                                std::chrono::seconds(requested_seconds_);
                            if (requested_end < duration_deadline_) {
                                duration_deadline_ = requested_end + kRawHciCleanupTimeout;
                                absolute_deadline_ = duration_deadline_ + kRawHciCleanupTimeout;
                            }
                            result = {RawHciPollKind::Ready, "Raw HCI ready"};
                        }
                        else if (update.message == "Restoring")
                            result = {RawHciPollKind::Restoring, "Restoring Bluetooth controller"};
                        else result = {RawHciPollKind::Acquiring, "Acquiring Bluetooth controller"};
                        break;
                    case RawHciUpdateKind::Progress:
                        result = {RawHciPollKind::Progress, "Advertising " +
                            std::to_string(update.current) + "/" + std::to_string(update.total) +
                            " from " + update.address, update.current, update.total,
                            update.address, update.payload};
                        break;
                    case RawHciUpdateKind::Done:
                        restored_ = true;
                        terminal_reported_ = true;
                        result = {RawHciPollKind::Completed, "Finished; Bluetooth controller restored"};
                        // A terminal report ends the protocol. Close helper stdin even when
                        // completion was natural so a wedged helper cannot keep the session
                        // active indefinitely after claiming cleanup.
                        stop();
                        break;
                    case RawHciUpdateKind::Error:
                        terminal_reported_ = true;
                        restored_ = update.restored;
                        result = {RawHciPollKind::Failure, !update.restored ?
                            "Bluetooth controller restoration failed: " + update.message : update.message};
                        stop();
                        break;
                }
            }
        }
    }
    if (child_ > 0) {
        int status{};
        const auto reaped = waitpid(child_, &status, WNOHANG);
        if (reaped == child_ || (reaped < 0 && errno == ECHILD)) {
            // No status/progress line can substitute for the helper's explicit terminal
            // restoration report. Always surface an unverified exit fail-closed.
            if (!terminal_reported_ && !protocol_failed_) {
                if (ready_timeout_reported_) {
                    result = {RawHciPollKind::Failure,
                        "Raw HCI helper missed Ready deadline; restoration not verified"};
                } else if (duration_timeout_reported_) {
                    result = {RawHciPollKind::Failure,
                        "Raw HCI helper exceeded duration and cleanup deadline; restoration not verified"};
                } else if (reaped == child_ && WIFSIGNALED(status)) {
                    result = {RawHciPollKind::Failure,
                        "Raw HCI helper died from an uncatchable or fatal signal; restoration not verified"};
                } else {
                    result = {RawHciPollKind::Failure, raw_hci_process_exit_message(false, false)};
                }
            }
            finish();
            return result;
        }
        if (reaped < 0 && errno != EINTR) {
            finish();
            return {RawHciPollKind::Failure, "Raw HCI helper process cleanup failed"};
        }
        const auto now = std::chrono::steady_clock::now();
        if (!stopping_ && !ready_ && now >= ready_deadline_) {
            ready_timeout_reported_ = true;
            result = {RawHciPollKind::Failure, "Raw HCI helper missed Ready deadline; stopping"};
            stop();
        } else if (!stopping_ && ready_ && now >= duration_deadline_) {
            duration_timeout_reported_ = true;
            result = {RawHciPollKind::ExpectedStop,
                "Raw HCI helper reached bounded duration; restoring controller"};
            stop();
        }
        if (stopping_) {
            const auto elapsed = now - stop_started_;
            if (!term_sent_ && elapsed >= kRawHciTermGrace) {
                (void)kill(child_, SIGTERM);
                term_sent_ = true;
            } else if (!kill_sent_ && (elapsed >= kRawHciKillGrace || now >= absolute_deadline_)) {
                (void)kill(child_, SIGKILL);
                kill_sent_ = true;
                result = {RawHciPollKind::Failure, "Raw HCI helper killed; restoration not verified"};
                restored_ = false;
            }
        }
    }
    return result;
#else
    return {};
#endif
}

} // namespace platform
