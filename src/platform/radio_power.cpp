// SPDX-License-Identifier: AGPL-3.0-only
#include "radio_power.h"
#include "wireless_adapters.h"
#include "ble_classify.h"
#include "deauth_attack.h"
#include "csa_attack.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <thread>

#if defined(__linux__)
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#if !USE_DESKTOP
#include <spawn.h>
extern char** environ;
#endif
#endif

namespace platform {
namespace {
bool parse_canonical_unsigned(std::string_view digits, unsigned& value) noexcept {
    if (digits.empty() || (digits.size() > 1 && digits.front() == '0')) return false;
    unsigned parsed{};
    for (const char digit : digits) {
        if (digit < '0' || digit > '9') return false;
        const auto part = static_cast<unsigned>(digit - '0');
        if (parsed > (std::numeric_limits<unsigned>::max() - part) / 10) return false;
        parsed = parsed * 10 + part;
    }
    value = parsed;
    return true;
}
}

bool parse_attack_grant(std::string_view reply, unsigned& seconds,
                        unsigned& frames) noexcept {
    constexpr std::string_view prefix{"ATTACK "};
    if (reply.substr(0, prefix.size()) != prefix) return false;
    reply.remove_prefix(prefix.size());
    const auto separator = reply.find(' ');
    if (separator == std::string_view::npos || reply.find(' ', separator + 1) != std::string_view::npos)
        return false;
    unsigned parsed_seconds{}, parsed_frames{};
    if (!parse_canonical_unsigned(reply.substr(0, separator), parsed_seconds) ||
        !parse_canonical_unsigned(reply.substr(separator + 1), parsed_frames) ||
        parsed_seconds < 1 || parsed_seconds > kMaxAttackSeconds ||
        parsed_frames < 1 || parsed_frames > kMaxAttackFrames)
        return false;
    seconds = parsed_seconds;
    frames = parsed_frames;
    return true;
}

bool parse_transmit_reply(std::string_view reply, unsigned expected,
                          unsigned& accepted, bool& partial) noexcept {
    if (expected == 0 || expected > kMaxAttackFrames) return false;

    constexpr std::string_view sent_prefix{"SENT "};
    constexpr std::string_view partial_prefix{"PARTIAL "};
    bool parsed_partial{};
    std::string_view digits;
    if (reply.substr(0, sent_prefix.size()) == sent_prefix) {
        digits = reply.substr(sent_prefix.size());
    } else if (reply.substr(0, partial_prefix.size()) == partial_prefix) {
        parsed_partial = true;
        digits = reply.substr(partial_prefix.size());
    } else {
        return false;
    }
    unsigned value{};
    if (!parse_canonical_unsigned(digits, value)) return false;
    if (parsed_partial ? value >= expected : value != expected) return false;
    accepted = value;
    partial = parsed_partial;
    return true;
}

MonitorSession::~MonitorSession() { stop(); }

std::string MonitorSession::start(const std::string& name) {
    return start({{}, name, {}});
}

std::string MonitorSession::start(MonitorIdentity identity) {
    std::lock_guard<std::mutex> lock(mutex_);
#if defined(__linux__) && !USE_DESKTOP
    const auto& name = identity.interface_name;
    if (name.empty() || identity.ifindex.empty() || identity.phy_path.empty() ||
        (identity.permanent_mac.empty() && identity.device_path.empty()))
        return "Monitor identity unavailable";
    int ends[2];
    if (channel_ >= 0 || child_ > 0 || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0)
        return "Monitor session unavailable";
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
        if (!err) err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
        char client[] = "/usr/lib/marauder/radio-client", operation[] = "monitor";
        std::string mac = identity.permanent_mac.empty() ? "-" : identity.permanent_mac;
        std::string device = identity.device_path.empty() ? "-" : identity.device_path;
        std::string recovery = identity.recovery_only ? "1" : "0";
        char* args[] = {client, operation, const_cast<char*>(name.c_str()),
                        const_cast<char*>(identity.ifindex.c_str()), const_cast<char*>(mac.c_str()),
                        const_cast<char*>(device.c_str()), const_cast<char*>(identity.phy_path.c_str()),
                        const_cast<char*>(recovery.c_str()), nullptr};
        if (!err) err = posix_spawn(&child_, client, &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(ends[1]);
    if (err) { close(ends[0]); return "Cannot open monitor helper"; }
    channel_ = ends[0];
    std::string line;
    bool startup_timeout{};
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kMonitorStartupTimeoutMs);
    while (line.size() < 128) {
        const auto remaining = deadline - std::chrono::steady_clock::now();
        if (remaining <= std::chrono::steady_clock::duration::zero()) { startup_timeout = true; break; }
        auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();
        if (milliseconds <= 0) milliseconds = 1;
        pollfd ready{channel_, POLLIN, 0};
        const auto status = poll(&ready, 1, static_cast<int>(milliseconds));
        if (status < 0 && errno == EINTR) continue;
        if (status == 0) { startup_timeout = true; break; }
        if (status < 0 || !(ready.revents & POLLIN)) break;
        char c;
        const auto n = recv(channel_, &c, 1, MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n != 1) break;
        if (c == '\n') break;
        line += c;
    }
    if (line != "Monitor on") {
        (void)stop_locked();
    } else {
        identity_ = std::move(identity);
        ++generation_;
    }
    return line.empty() ? (startup_timeout ? "Monitor helper startup timeout" :
                                             "Monitor permission unavailable") : line;
#else
    return "Device control unavailable";
#endif
}

MonitorHealth MonitorSession::health() {
    std::lock_guard<std::mutex> lock(mutex_);
    bool child_alive = child_ > 0;
#if defined(__linux__)
    if (child_alive) {
        int status{};
        const auto waited = waitpid(child_, &status, WNOHANG);
        if (waited == child_ || (waited < 0 && errno == ECHILD)) {
            child_ = -1;
            child_alive = false;
            poison_channel();
            ++generation_;
        }
    }
    bool control_ready = channel_ >= 0;
    if (control_ready) {
        pollfd state{channel_, POLLOUT, 0};
        const auto polled = poll(&state, 1, 0);
        if (polled < 0 || (polled > 0 && (state.revents & (POLLERR | POLLHUP | POLLNVAL)))) {
            poison_channel();
            control_ready = false;
            ++generation_;
        }
    }
#else
    const bool control_ready = false;
#endif
#if USE_DESKTOP
    child_alive = control_ready;
#endif
    return {child_alive && control_ready, child_alive, control_ready, identity_, generation_};
}

bool MonitorSession::recoverable_control_failure(std::string_view error) noexcept {
    return error == "Monitor session unavailable" || error == "Monitor request unavailable" ||
           error == "Monitor helper disconnected" || error == "Transmit helper timeout" ||
           error == "Monitor capture unavailable" || error == "Monitor control channel unavailable";
}

MonitorRecoveryGate monitor_recovery_gate(std::string_view selected_stable_id,
                                          std::string_view live_stable_id, bool monitor_on,
                                          bool connected, bool busy, const MonitorHealth& health,
                                          const MonitorIdentity& expected) noexcept {
    if (selected_stable_id.empty() || selected_stable_id != live_stable_id)
        return MonitorRecoveryGate::StableMismatch;
    if (!monitor_on || connected) return MonitorRecoveryGate::ManagedOrConnected;
    if (health.ready && health.identity == expected) return MonitorRecoveryGate::Ready;
    if (busy) return MonitorRecoveryGate::Busy;
    return MonitorRecoveryGate::Restart;
}

bool monitor_generation_current(std::uint64_t completed, std::uint64_t current) noexcept {
    return completed == current;
}

std::string MonitorSession::tune(unsigned mhz) {
    std::lock_guard<std::mutex> lock(mutex_);
    return request_line(std::to_string(mhz) + "\n");
}

void MonitorSession::poison_channel() noexcept {
#if defined(__linux__)
    if (channel_ >= 0) {
        shutdown(channel_, SHUT_RDWR);
        close(channel_);
    }
#endif
    channel_ = -1;
}

std::string MonitorSession::request_line(const std::string& command, int timeout_ms) {
#if defined(__linux__)
#if USE_DESKTOP
    if (channel_ < 0) return "Monitor request unavailable";
#endif
    if (channel_ < 0 || command.empty() || command.back() != '\n')
        return "Monitor session unavailable";

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(std::max(timeout_ms, 0));
    const auto wait_for = [&](short events) {
        for (;;) {
            const auto remaining = deadline - std::chrono::steady_clock::now();
            if (remaining <= std::chrono::steady_clock::duration::zero()) return 0;
            auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();
            if (milliseconds <= 0) milliseconds = 1;
            if (milliseconds > std::numeric_limits<int>::max())
                milliseconds = std::numeric_limits<int>::max();
            pollfd ready{channel_, events, 0};
            const auto status = poll(&ready, 1, static_cast<int>(milliseconds));
            if (status < 0 && errno == EINTR) continue;
            if (status <= 0) return status;
            if (ready.revents & (POLLERR | POLLNVAL)) return -1;
            if (ready.revents & events) return 1;
            if (ready.revents & POLLHUP) return -1;
        }
    };

    std::size_t offset{};
    while (offset < command.size()) {
        const auto ready = wait_for(POLLOUT);
        if (ready == 0) {
            poison_channel();
            return "Transmit helper timeout";
        }
        if (ready < 0) {
            poison_channel();
            return "Monitor helper disconnected";
        }
        const auto count = send(channel_, command.data() + offset, command.size() - offset,
                                MSG_NOSIGNAL | MSG_DONTWAIT);
        if (count > 0) {
            offset += static_cast<std::size_t>(count);
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        poison_channel();
        return "Monitor helper disconnected";
    }

    std::string reply;
    for (;;) {
        const auto ready = wait_for(POLLIN);
        if (ready == 0) {
            poison_channel();
            return "Transmit helper timeout";
        }
        if (ready < 0) {
            poison_channel();
            return "Monitor helper disconnected";
        }
        char c;
        const auto count = recv(channel_, &c, 1, MSG_DONTWAIT);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (count != 1) {
            poison_channel();
            return "Monitor helper disconnected";
        }
        if (c == '\n') return reply;
        if (reply.size() >= 64) {
            poison_channel();
            return "Monitor helper protocol error";
        }
        reply += c;
    }
#else
    (void)command; (void)timeout_ms;
#endif
    return "Monitor request unavailable";
}

std::string MonitorSession::begin_attack(unsigned seconds, unsigned frame_budget) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (seconds < 1 || seconds > kMaxAttackSeconds ||
        frame_budget < 1 || frame_budget > kMaxAttackFrames)
        return "Invalid attack window";
    return request_line("BEGIN_ATTACK " + std::to_string(seconds) + " " +
                        std::to_string(frame_budget) + "\n");
}

std::string MonitorSession::begin_handshake() {
    std::lock_guard<std::mutex> lock(mutex_);
    return request_line("BEGIN_HANDSHAKE 120 1440\n");
}

std::string MonitorSession::renew_handshake() {
    std::lock_guard<std::mutex> lock(mutex_);
    return request_line("RENEW_HANDSHAKE 120 1440\n");
}

std::string MonitorSession::finish_handshake() {
    std::lock_guard<std::mutex> lock(mutex_);
    return request_line("FINISH_HANDSHAKE\n");
}

std::string MonitorSession::end_attack() {
    std::lock_guard<std::mutex> lock(mutex_);
    return request_line("END_ATTACK\n");
}

std::string MonitorSession::deauthenticate(const std::string& bssid, const std::string& target, unsigned rounds) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto ap = bssid;
    auto station = target;
    const auto lower = [](std::string& value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
    };
    lower(ap); lower(station);
    if (!platform::wireless::valid_unicast_mac(ap) ||
        (station != "ff:ff:ff:ff:ff:ff" && !platform::wireless::valid_unicast_mac(station)) ||
        rounds < 1 || rounds > 3) return "Invalid deauth request";
    const auto command = "DEAUTH " + ap + " " + station + " " + std::to_string(rounds) + "\n";
#if USE_DESKTOP
    if (channel_ < 0) return "Transmit request unavailable";
#endif
    return request_line(command);
}

std::string MonitorSession::handshake_deauthenticate(const std::string& bssid,
                                                      const std::string& target, unsigned rounds) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto ap = bssid;
    auto station = target;
    const auto lower = [](std::string& value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
    };
    lower(ap); lower(station);
    if (!platform::wireless::valid_unicast_mac(ap) ||
        (station != "ff:ff:ff:ff:ff:ff" && !platform::wireless::valid_unicast_mac(station)) ||
        rounds < 1 || rounds > 3)
        return "Invalid deauth request";
    const auto command = "HANDSHAKE_DEAUTH " + ap + " " + station + " " +
                         std::to_string(rounds) + "\n";
#if USE_DESKTOP
    if (channel_ < 0) return "Transmit request unavailable";
#endif
    return request_line(command);
}

std::string MonitorSession::channel_switch(const std::string& bssid, const std::string& ssid,
                                                   unsigned source_frequency_mhz, unsigned target_frequency_mhz,
                                                   unsigned beacon_interval, unsigned capability, unsigned rounds) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto ap = bssid;
    std::transform(ap.begin(), ap.end(), ap.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (!platform::wireless::valid_unicast_mac(ap) || ssid.size() > 32 || !source_frequency_mhz ||
        !target_frequency_mhz || source_frequency_mhz == target_frequency_mhz ||
        !beacon_interval || beacon_interval > 65535 ||
        capability > 65535 || rounds < 1 || rounds > 3) return "Invalid CSA request";
    static constexpr char digits[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(ssid.size() * 2);
    for (const auto byte : ssid) {
        const auto value = static_cast<unsigned char>(byte);
        encoded.push_back(digits[value >> 4]); encoded.push_back(digits[value & 15]);
    }
    if (encoded.empty()) encoded = "-";
    const auto command = "CSA " + ap + " " + std::to_string(source_frequency_mhz) + " " +
        std::to_string(target_frequency_mhz) + " " + std::to_string(beacon_interval) + " " +
        std::to_string(capability) + " " + encoded + " " + std::to_string(rounds) + "\n";
    if (command.size() >= 128)
        return "Monitor session unavailable";
#if USE_DESKTOP
    if (channel_ < 0) return "Transmit request unavailable";
#endif
    return request_line(command);
}

MonitorCaptureResult MonitorSession::capture() {
    std::lock_guard<std::mutex> lock(mutex_);
#if defined(__linux__)
    constexpr char command[] = "CAPTURE\n";
    if (channel_ < 0) return {-1, "Monitor session unavailable", true};
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kMonitorRequestTimeoutMs);
    const auto wait_for = [&](short events) {
        for (;;) {
            const auto remaining = deadline - std::chrono::steady_clock::now();
            if (remaining <= std::chrono::steady_clock::duration::zero()) return 0;
            auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();
            if (milliseconds <= 0) milliseconds = 1;
            pollfd ready{channel_, events, 0};
            const auto status = poll(&ready, 1, static_cast<int>(milliseconds));
            if (status < 0 && errno == EINTR) continue;
            if (status <= 0 || (ready.revents & (POLLERR | POLLHUP | POLLNVAL)))
                return status == 0 ? 0 : -1;
            return ready.revents & events ? 1 : -1;
        }
    };
    std::size_t sent{};
    while (sent < sizeof(command) - 1) {
        const auto ready = wait_for(POLLOUT);
        if (ready <= 0) {
            poison_channel();
            return {-1, ready == 0 ? "Transmit helper timeout" : "Monitor helper disconnected", true};
        }
        const auto count = send(channel_, command + sent, sizeof(command) - 1 - sent,
                                MSG_NOSIGNAL | MSG_DONTWAIT);
        if (count > 0) { sent += static_cast<std::size_t>(count); continue; }
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        poison_channel();
        return {-1, "Monitor helper disconnected", true};
    }
    const auto ready = wait_for(POLLIN);
    if (ready <= 0) {
        poison_channel();
        return {-1, ready == 0 ? "Transmit helper timeout" : "Monitor helper disconnected", true};
    }
    char reply[64]{};
    constexpr std::size_t kMaxReceivedFds = 16;
    char control[CMSG_SPACE(sizeof(int) * kMaxReceivedFds)]{};
    iovec payload{reply, sizeof(reply)};
    msghdr message{};
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    const auto count = recvmsg(channel_, &message, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
    if (count <= 0) { poison_channel(); return {-1, "Monitor helper disconnected", true}; }
    std::vector<int> received;
    bool malformed_control{};
    for (auto* item = CMSG_FIRSTHDR(&message); item; item = CMSG_NXTHDR(&message, item)) {
        if (item->cmsg_level != SOL_SOCKET || item->cmsg_type != SCM_RIGHTS) continue;
        if (item->cmsg_len < CMSG_LEN(sizeof(int))) { malformed_control = true; continue; }
        const auto bytes = item->cmsg_len - CMSG_LEN(0);
        if (bytes % sizeof(int)) { malformed_control = true; continue; }
        const auto descriptors = bytes / sizeof(int);
        const auto begin = reinterpret_cast<const int*>(CMSG_DATA(item));
        received.insert(received.end(), begin, begin + descriptors);
    }
    const auto reject = [&](const char* error) {
        for (const auto fd : received) if (fd >= 0) close(fd);
        poison_channel();
        return MonitorCaptureResult{-1, error, false};
    };
    if ((message.msg_flags & (MSG_CTRUNC | MSG_TRUNC)) || malformed_control)
        return reject("Monitor capture control truncated");
    if (count != 3 || std::memcmp(reply, "FD\n", 3) != 0)
        return reject("Monitor capture protocol error");
    if (received.size() != 1)
        return reject(received.empty() ? "Monitor capture descriptor missing" :
                                       "Monitor capture descriptor count invalid");
    return {received.front(), {}, false};
#else
    return {-1, "Monitor capture unavailable", true};
#endif
}

int MonitorSession::capture_socket() {
    return capture().fd;
}

std::string MonitorSession::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_locked();
}

bool MonitorSession::reap_child_bounded(int& status) noexcept {
#if defined(__linux__)
    if (child_ <= 0) return true;
    const auto wait_until = [&](std::chrono::steady_clock::time_point deadline) {
        while (std::chrono::steady_clock::now() < deadline) {
            const auto rc = waitpid(child_, &status, WNOHANG);
            if (rc == child_) return true;
            if (rc < 0 && errno == ECHILD) return true;
            if (rc < 0 && errno != EINTR) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    };
    if (wait_until(std::chrono::steady_clock::now() + std::chrono::milliseconds(kMonitorReapGraceMs)))
        return true;
    (void)kill(child_, SIGTERM);
    if (wait_until(std::chrono::steady_clock::now() + std::chrono::milliseconds(kMonitorReapGraceMs)))
        return true;
    (void)kill(child_, SIGKILL);
    return wait_until(std::chrono::steady_clock::now() + std::chrono::milliseconds(kMonitorReapGraceMs));
#else
    (void)status;
    return true;
#endif
}

std::string MonitorSession::stop_locked() {
#if defined(__linux__)
    if (channel_ >= 0) shutdown(channel_, SHUT_WR);
    if (channel_ >= 0 || child_ > 0) {
        int status{};
        if (channel_ >= 0) close(channel_);
        channel_ = -1;
        const auto had_child = child_ > 0;
        const auto reaped = reap_child_bounded(status);
        channel_ = child_ = -1;
        identity_ = {};
        ++generation_;
        if (!reaped || (had_child && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)))
            return "Check adapter restore";
    }
#endif
    return "Monitor off";
}

GpsSession::~GpsSession() { stop(); }

void GpsSession::stop() {
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ >= 0) {
        shutdown(socket_, SHUT_WR);
        if (child_ > 0) {
            const auto wait_until = [&](std::chrono::steady_clock::time_point deadline) {
                while (std::chrono::steady_clock::now() < deadline) {
                    const auto result = waitpid(child_, nullptr, WNOHANG);
                    if (result == child_ || (result < 0 && errno == ECHILD)) return true;
                    if (result < 0 && errno != EINTR) return false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                return false;
            };
            if (!wait_until(std::chrono::steady_clock::now() + std::chrono::seconds(1))) {
                kill(child_, SIGTERM);
                if (!wait_until(std::chrono::steady_clock::now() + std::chrono::seconds(1))) {
                    kill(child_, SIGKILL);
                    (void)waitpid(child_, nullptr, 0);
                }
            }
        }
        close(socket_);
    }
#endif
    child_ = socket_ = -1;
    pending_.clear();
    position_valid_ = false;
}

bool GpsSession::start(const std::string& id, bool force_wake) {
    stop();
#if defined(__linux__) && !USE_DESKTOP
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) return false;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
        if (!err) err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
        char program[] = "/usr/lib/marauder/gps-session";
        char wake_arg[] = "wake-force";
        char* args[] = {program, const_cast<char*>(id.c_str()), force_wake ? wake_arg : nullptr, nullptr};
        if (!err) err = posix_spawn(&child_, program, &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(ends[1]);
    if (!err) { socket_ = ends[0]; return true; }
    close(ends[0]);
#endif
    return false;
}

std::string GpsSession::poll() {
    std::string state;
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ < 0) return {};
    char buffer[256];
    for (;;) {
        auto n = recv(socket_, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { stop(); return "Unavailable"; }
        pending_.append(buffer, n);
        std::size_t end;
        while ((end = pending_.find('\n')) != std::string::npos) {
            state = pending_.substr(0, end);
            pending_.erase(0, end + 1);
            const auto first = state.find('\t');
            if (first != std::string::npos) {
                const auto second = state.find('\t', first + 1);
                if (second != std::string::npos) {
                    try {
                        const auto lat = std::stoll(state.substr(first + 1, second - first - 1));
                        const auto lon = std::stoll(state.substr(second + 1));
                        if (lat >= -900000000 && lat <= 900000000 &&
                            lon >= -1800000000 && lon <= 1800000000 && (lat || lon)) {
                            latitude_e7_ = static_cast<int32_t>(lat);
                            longitude_e7_ = static_cast<int32_t>(lon);
                            position_time_ = std::chrono::steady_clock::now();
                            position_valid_ = true;
                        }
                    } catch (const std::exception&) { position_valid_ = false; }
                }
                state.resize(first);
            } else if (state == "No fix" || state == "No data" || state == "Wait" ||
                       state == "Unavailable" || state == "Missing" || state == "Busy") {
                position_valid_ = false;
            }
        }
    }
#endif
    return state;
}
bool GpsSession::position(int32_t& latitude_e7, int32_t& longitude_e7) const {
    if (!position_valid_ || std::chrono::steady_clock::now() - position_time_ > std::chrono::seconds(10))
        return false;
    latitude_e7 = latitude_e7_;
    longitude_e7 = longitude_e7_;
    return true;
}

BluetoothSession::~BluetoothSession() { stop(); }
void BluetoothSession::stop() {
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ >= 0) {
        shutdown(socket_, SHUT_WR);
        if (child_ > 0) {
            int status{};
            bool exited = false;
            for (int attempt = 0; attempt < 20; ++attempt) {
                const auto result = waitpid(child_, &status, WNOHANG);
                if (result == child_ || (result < 0 && errno == ECHILD)) { exited = true; break; }
                if (result < 0 && errno != EINTR) break;
                usleep(100000);
            }
            if (!exited) {
                kill(child_, SIGTERM);
                while (waitpid(child_, &status, 0) < 0 && errno == EINTR) {}
            }
        }
        close(socket_);
    }
#endif
    child_ = socket_ = -1;
    pending_.clear();
}
bool BluetoothSession::start(const std::string& adapter, bool le_only) {
    stop();
    if (adapter.size() < 4 || adapter.size() > 6 || adapter.compare(0, 3, "hci") != 0 ||
        !std::all_of(adapter.begin() + 3, adapter.end(),
                     [](unsigned char c) { return c >= '0' && c <= '9'; }))
        return false;
#if defined(__linux__) && !USE_DESKTOP
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) return false;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
        if (!err) err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
        char program[] = "/usr/lib/marauder/bluetooth-session";
        char le[] = "le";
        char* args[] = {program, const_cast<char*>(adapter.c_str()), le_only ? le : nullptr, nullptr};
        if (!err) err = posix_spawn(&child_, program, &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(ends[1]);
    if (!err) { socket_ = ends[0]; return true; }
    close(ends[0]);
#endif
    return false;
}
std::vector<BluetoothObservation> BluetoothSession::poll(std::string& status) {
    std::vector<BluetoothObservation> found;
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ < 0) return found;
    char buffer[1024];
    for (int reads = 0; reads < 8; ++reads) {
        const auto count = recv(socket_, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (status.empty()) status = "Bluetooth scan ended";
            stop();
            break;
        }
        pending_.append(buffer, static_cast<size_t>(count));
        if (pending_.size() > 8192) { status = "Bluetooth scan overflow"; stop(); break; }
        std::size_t end;
        while ((end = pending_.find('\n')) != std::string::npos) {
            const auto line = pending_.substr(0, end);
            pending_.erase(0, end + 1);
            if (line.compare(0, 7, "status\t") == 0) { status = line.substr(7); continue; }
            if (line.compare(0, 7, "device\t") != 0) continue;
            const auto a = line.find('\t', 7);
            if (a == std::string::npos) continue;
            const auto b = line.find('\t', a + 1);
            if (b == std::string::npos) continue;
            const auto c = line.find('\t', b + 1);
            if (c == std::string::npos) continue;
            const auto d = line.find('\t', c + 1);
            BluetoothObservation item{line.substr(7, a - 7), line.substr(a + 1, b - a - 1),
                                      line.substr(c + 1, d == std::string::npos ? d : d - c - 1)};
            if (d != std::string::npos) {
                const auto e = line.find('\t', d + 1);
                const auto f = e == std::string::npos ? e : line.find('\t', e + 1);
                const auto g = f == std::string::npos ? f : line.find('\t', f + 1);
                if (g == std::string::npos) continue;
                item.manufacturer_data = line.substr(d + 1, e - d - 1);
                item.service_data = line.substr(e + 1, f - e - 1);
                item.advertising_data = line.substr(f + 1, g - f - 1);
                item.uuids = line.substr(g + 1);
            }
            try { item.rssi = std::stoi(line.substr(b + 1, c - b - 1)); }
            catch (const std::exception&) { continue; }
            if (item.address.size() != 17 || item.rssi < -127 || item.rssi > 20) continue;
            bool valid = true;
            for (std::size_t i = 0; i < item.address.size(); ++i)
                valid &= i % 3 == 2 ? item.address[i] == ':' :
                    std::isxdigit(static_cast<unsigned char>(item.address[i])) != 0;
            if (valid) found.push_back(std::move(item));
        }
    }
#endif
    return found;
}

BluetoothAdvertiseSession::~BluetoothAdvertiseSession() {
    stop();
#if defined(__linux__) && !USE_DESKTOP
    if (child_ > 0) {
        (void)kill(child_, SIGTERM);
        int status{};
        bool reaped = false;
        for (int attempt = 0; attempt < 20; ++attempt) {
            const auto result = waitpid(child_, &status, WNOHANG);
            if (result == child_ || (result < 0 && errno == ECHILD)) {
                reaped = true;
                break;
            }
            if (result < 0 && errno != EINTR) break;
            usleep(10000);
        }
        if (!reaped) {
            (void)kill(child_, SIGKILL);
            while (waitpid(child_, &status, 0) < 0 && errno == EINTR) {}
        }
        child_ = -1;
    }
#endif
    finish_stop();
}
void BluetoothAdvertiseSession::finish_stop() {
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ >= 0) close(socket_);
#endif
    socket_ = -1;
    child_ = -1;
    ready_ = stopping_ = term_sent_ = kill_sent_ = false;
    pending_.clear();
    adapter_lease_.release();
}
void BluetoothAdvertiseSession::stop() {
#if defined(__linux__) && !USE_DESKTOP
    if (!stopping_ && socket_ >= 0) {
        stopping_ = true;
        stop_started_ = std::chrono::steady_clock::now();
        shutdown(socket_, SHUT_WR);
    }
#else
    finish_stop();
#endif
}
bool BluetoothAdvertiseSession::start(const std::string& adapter, const std::string& stable_id,
                                        const std::string& swift_name) {
    stop();
    if (child_ > 0 || socket_ >= 0) return false;
    const bool adapter_ok = adapter.size() >= 4 && adapter.size() <= 6 &&
        adapter.compare(0, 3, "hci") == 0 &&
        std::all_of(adapter.begin() + 3, adapter.end(),
                    [](unsigned char c) { return c >= '0' && c <= '9'; });
    const bool id_ok = stable_id.size() == 64 &&
        std::all_of(stable_id.begin(), stable_id.end(),
                    [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    const bool name_ok = !swift_name.empty() && swift_name.size() <= 10 &&
        std::all_of(swift_name.begin(), swift_name.end(),
                    [](unsigned char c) { return std::isalpha(c) != 0; });
    if (!adapter_ok || !id_ok || !name_ok) return false;
#if defined(__linux__) && !USE_DESKTOP
    if (!adapter_lease_.acquire(stable_id)) return false;
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) {
        adapter_lease_.release();
        return false;
    }
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
        if (!err) err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
        char program[] = "/usr/lib/marauder/bluetooth-advertise-session";
        char* args[] = {program, const_cast<char*>(adapter.c_str()), const_cast<char*>(stable_id.c_str()),
                        const_cast<char*>(swift_name.c_str()), nullptr};
        if (!err) err = posix_spawn(&child_, program, &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(ends[1]);
    if (!err) {
        socket_ = ends[0];
        stopping_ = term_sent_ = kill_sent_ = false;
        return true;
    }
    close(ends[0]);
    adapter_lease_.release();
#endif
    return false;
}
std::string BluetoothAdvertiseSession::poll() {
#if defined(__linux__) && !USE_DESKTOP
    if (child_ > 0) {
        int status{};
        const auto reaped = waitpid(child_, &status, WNOHANG);
        if (reaped == child_ || (reaped < 0 && errno == ECHILD)) {
            const auto result = (ready_ || stopping_) ? "Finished" : "Bluetooth advertiser unavailable";
            finish_stop();
            return result;
        }
        if (reaped < 0 && errno != EINTR) {
            finish_stop();
            return "Bluetooth advertiser cleanup failed";
        }
        if (stopping_) {
            const auto elapsed = std::chrono::steady_clock::now() - stop_started_;
            if (!term_sent_ && elapsed > std::chrono::seconds(1)) {
                (void)kill(child_, SIGTERM);
                term_sent_ = true;
            } else if (!kill_sent_ && elapsed > std::chrono::seconds(2)) {
                (void)kill(child_, SIGKILL);
                kill_sent_ = true;
            }
        }
    }
    if (socket_ < 0) return {};
    char buffer[256];
    for (int reads = 0; reads < 4; ++reads) {
        const auto count = recv(socket_, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            const auto result = (ready_ || stopping_) ? "Finished" : "Bluetooth advertiser unavailable";
            if (!stopping_) stop();
            return result;
        }
        pending_.append(buffer, static_cast<std::size_t>(count));
        if (pending_.size() > 1024) { stop(); return "Bluetooth advertiser protocol error"; }
        std::size_t end;
        while ((end = pending_.find('\n')) != std::string::npos) {
            const auto line = pending_.substr(0, end);
            pending_.erase(0, end + 1);
            if (line == "status\tReady") {
                ready_ = true;
                if (!stopping_) return "Advertising";
                continue;
            }
            if (line == "status\tDone") { stop(); return "Finished"; }
            if (line.compare(0, 7, "status\t") == 0) {
                const auto message = line.substr(7, 80);
                stop();
                return message.empty() ? "Bluetooth advertiser unavailable" : message;
            }
        }
    }
#endif
    return {};
}


BluetoothFindMySoundSession::~BluetoothFindMySoundSession() { (void)stop(); }

bool is_airtag_advertisement(std::string_view manufacturer_data) {
    std::size_t start{};
    while (start < manufacturer_data.size()) {
        const auto end = manufacturer_data.find(',', start);
        const auto field = manufacturer_data.substr(
            start, end == std::string_view::npos ? manufacturer_data.size() - start : end - start);
        if (field.size() >= 7 && field.substr(0, 7) == "004C:12") {
            const auto payload = field.substr(5);
            if (payload.size() % 2 == 0 &&
                std::all_of(payload.begin(), payload.end(), [](unsigned char c) {
                    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
                })) return true;
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return false;
}

bool accumulate_airtag_evidence(bool prior, std::string_view manufacturer_data) noexcept {
    return prior || is_airtag_advertisement(manufacturer_data);
}

bool is_findmy_submission_uncertain(std::string_view status) noexcept {
    return status.rfind("AirTag command submission uncertain", 0) == 0 ||
           status == "Cancellation requested after command submission" ||
           status.find("AirTag command submission uncertain") != std::string_view::npos;
}

bool is_findmy_accepted_status(std::string_view status) noexcept {
    return status.rfind("Accepted ", 0) == 0;
}

bool is_findmy_cleanup_warning(std::string_view status) noexcept {
    return status.rfind("Command accepted; cleanup failed", 0) == 0 ||
           status.rfind("AirTag command response received; cleanup failed", 0) == 0;
}

bool preserve_findmy_stop_status(std::string_view status) noexcept {
    return !status.empty() && status != "Find My sound cancelled" &&
           !is_findmy_accepted_status(status);
}

std::string findmy_cancel_status(std::string_view helper_status, bool timed_out) {
    if (preserve_findmy_stop_status(helper_status)) return std::string(helper_status);
    return timed_out ? "Find My sound request timed out" : "Find My sound request cancelled";
}

std::string BluetoothFindMySoundSession::ingest_output(std::string_view bytes) {
    pending_.append(bytes.data(), bytes.size());
    if (pending_.size() > 1024) {
        terminal_status_ = "Find My sound helper protocol error";
        return {};
    }
    std::string update;
    std::size_t line_end;
    while ((line_end = pending_.find('\n')) != std::string::npos) {
        const auto line = pending_.substr(0, line_end);
        pending_.erase(0, line_end + 1);
        if (line.compare(0, 9, "progress\t") == 0) {
            update = line.substr(9, 80);
            last_progress_ = update;
        }
        else if (line.compare(0, 7, "status\t") == 0)
            terminal_status_ = line.substr(7, 80);
    }
    return update;
}

std::string BluetoothFindMySoundSession::drain_output() {
    std::string update;
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ < 0) return update;
    char buffer[256];
    for (;;) {
        const auto count = recv(socket_, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count > 0) {
            const auto next = ingest_output(
                std::string_view(buffer, static_cast<std::size_t>(count)));
            if (!next.empty()) update = next;
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        break;
    }
#endif
    return update;
}

void BluetoothFindMySoundSession::finish_stop() {
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ >= 0) close(socket_);
#endif
    socket_ = child_ = -1;
    pending_.clear();
    terminal_status_.clear();
    adapter_lease_.release();
}

std::string BluetoothFindMySoundSession::stop() {
    std::string result;
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ >= 0) shutdown(socket_, SHUT_WR);
    if (child_ > 0) {
        int status{};
        bool reaped = false;
        for (int attempt = 0; attempt < 300; ++attempt) {
            const auto result = waitpid(child_, &status, WNOHANG);
            if (result == child_ || (result < 0 && errno == ECHILD)) { reaped = true; break; }
            if (result < 0 && errno != EINTR) break;
            usleep(50000);
        }
        if (!reaped) {
            (void)kill(child_, SIGTERM);
            for (int attempt = 0; attempt < 120; ++attempt) {
                const auto result = waitpid(child_, &status, WNOHANG);
                if (result == child_ || (result < 0 && errno == ECHILD)) { reaped = true; break; }
                if (result < 0 && errno != EINTR) break;
                usleep(50000);
            }
        }
        if (!reaped) {
            (void)kill(child_, SIGKILL);
            pid_t waited;
            do { waited = waitpid(child_, &status, 0); } while (waited < 0 && errno == EINTR);
            reaped = waited == child_ || (waited < 0 && errno == ECHILD);
        }
        (void)drain_output();
        result = terminal_status_;
        if (!reaped && result.empty()) result = "Find My sound cleanup failed";
    }
#endif
    finish_stop();
    return result;
}

bool BluetoothFindMySoundSession::start(const std::string& adapter, const std::string& stable_id,
                                         const std::string& address,
                                         const std::string& address_type,
                                         bool direct_airtag) {
    if (active()) return false;
    // Progress belongs to one helper invocation. Keep it after finish/stop so the
    // terminal consumer can classify a same-read progress+status pair, but never
    // carry it into the next invocation.
    last_progress_.clear();
    const bool adapter_ok = adapter.size() >= 4 && adapter.size() <= 6 &&
        adapter.compare(0, 3, "hci") == 0 &&
        std::all_of(adapter.begin() + 3, adapter.end(),
                    [](unsigned char c) { return c >= '0' && c <= '9'; });
    const bool id_ok = stable_id.size() == 64 &&
        std::all_of(stable_id.begin(), stable_id.end(),
                    [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    bool address_ok = address.size() == 17;
    for (std::size_t index = 0; address_ok && index < address.size(); ++index) {
        address_ok = index % 3 == 2 ? address[index] == ':' :
            std::isxdigit(static_cast<unsigned char>(address[index])) != 0;
    }
    const bool type_ok = address_type == "public" || address_type == "random";
    if (!adapter_ok || !id_ok || !address_ok || !type_ok) return false;
#if defined(__linux__) && !USE_DESKTOP
    if (!adapter_lease_.acquire(stable_id)) return false;
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) {
        adapter_lease_.release();
        return false;
    }
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
        if (!err) err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
        char program[] = "/usr/lib/marauder/bluetooth-findmy-sound";
        char airtag[] = "airtag";
        char bluez[] = "bluez";
        char* args[] = {program, const_cast<char*>(adapter.c_str()),
                        const_cast<char*>(stable_id.c_str()), const_cast<char*>(address.c_str()),
                        const_cast<char*>(address_type.c_str()), direct_airtag ? airtag : bluez,
                        nullptr};
        if (!err) err = posix_spawn(&child_, program, &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(ends[1]);
    if (!err) { socket_ = ends[0]; return true; }
    close(ends[0]);
    adapter_lease_.release();
#endif
    return false;
}

std::string BluetoothFindMySoundSession::poll() {
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ < 0) return {};
    const auto update = drain_output();
    if (child_ > 0) {
        int status{};
        const auto reaped = waitpid(child_, &status, WNOHANG);
        if (reaped == child_ || (reaped < 0 && errno == ECHILD)) {
            (void)drain_output();
            auto result = terminal_status_;
            if (result.empty()) {
                const bool clean = reaped < 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 0);
                result = clean ? "Find My sound ended without status" :
                                 "Find My sound helper unavailable";
            }
            finish_stop();
            return result;
        }
        if (reaped < 0 && errno != EINTR) {
            finish_stop();
            return "Find My sound cleanup failed";
        }
    }
    return update;
#else
    return {};
#endif
}

BluetoothHciSession::~BluetoothHciSession() { stop(); }
void BluetoothHciSession::stop() {
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ >= 0) {
        shutdown(socket_, SHUT_WR);
        if (child_ > 0) {
            int status{};
            bool exited = false;
            for (int attempt = 0; attempt < 20; ++attempt) {
                const auto result = waitpid(child_, &status, WNOHANG);
                if (result == child_ || (result < 0 && errno == ECHILD)) { exited = true; break; }
                if (result < 0 && errno != EINTR) break;
                usleep(50000);
            }
            if (!exited) {
                kill(child_, SIGTERM);
                while (waitpid(child_, &status, 0) < 0 && errno == EINTR) {}
            }
        }
        close(socket_);
    }
#endif
    socket_ = child_ = -1;
    ready_ = false;
    pending_.clear();
}
bool BluetoothHciSession::start(const std::string& adapter) {
    stop();
    if (adapter.size() < 4 || adapter.size() > 6 || adapter.compare(0, 3, "hci") != 0 ||
        !std::all_of(adapter.begin() + 3, adapter.end(),
                     [](unsigned char c) { return c >= '0' && c <= '9'; })) return false;
#if defined(__linux__) && !USE_DESKTOP
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) return false;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDIN_FILENO);
        if (!err) err = posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
        char client[] = "/usr/lib/marauder/radio-client", operation[] = "ble-monitor";
        char* args[] = {client, operation, const_cast<char*>(adapter.c_str()), nullptr};
        if (!err) err = posix_spawn(&child_, client, &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(ends[1]);
    if (err) { close(ends[0]); return false; }
    socket_ = ends[0];
    ready_ = false;
    started_ = std::chrono::steady_clock::now();
    return true;
#endif
    return false;
}
std::vector<BluetoothObservation> BluetoothHciSession::poll(std::string& status) {
    std::vector<BluetoothObservation> found;
#if defined(__linux__) && !USE_DESKTOP
    if (socket_ < 0) return found;
    char buffer[1024];
    for (int reads = 0; reads < 16; ++reads) {
        const auto count = recv(socket_, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { status = ready_ ? "Raw Bluetooth capture ended" : "Raw Bluetooth helper unavailable"; stop(); break; }
        pending_.append(buffer, static_cast<size_t>(count));
        if (pending_.size() > 32768) { status = "Raw Bluetooth capture overflow"; stop(); break; }
        size_t end;
        while ((end = pending_.find('\n')) != std::string::npos) {
            const auto line = pending_.substr(0, end);
            pending_.erase(0, end + 1);
            if (line == "status\tReady") { ready_ = true; status = "Ready"; continue; }
            if (line.compare(0, 4, "raw\t") != 0) continue;
            const auto a = line.find('\t', 4);
            const auto b = a == std::string::npos ? a : line.find('\t', a + 1);
            const auto c = b == std::string::npos ? b : line.find('\t', b + 1);
            if (c == std::string::npos) continue;
            const auto mac = line.substr(4, a - 4);
            if (mac.size() != 17) continue;
            int type{}, rssi{};
            try {
                type = std::stoi(line.substr(a + 1, b - a - 1));
                rssi = std::stoi(line.substr(b + 1, c - b - 1));
            } catch (const std::exception&) { continue; }
            if (type < 0 || type > 3 || rssi < -128 || rssi > 127) continue;
            const auto kind = type == 0 ? "public" : type == 1 ? "random" :
                              type == 2 ? "public identity" : "random identity";
            found.push_back(ble::decode_report(mac, kind, rssi, line.substr(c + 1)));
        }
    }
    if (socket_ >= 0 && !ready_ &&
        std::chrono::steady_clock::now() - started_ > std::chrono::seconds(6)) {
        status = "Raw Bluetooth helper timed out";
        stop();
    }
#endif
    return found;
}

std::string begin_radio_session() {
#if defined(__linux__) && !USE_DESKTOP
    char directory[] = "/tmp/marauder-radios-XXXXXX";
    if (mkdtemp(directory)) return directory;
#endif
    return {};
}

void end_radio_session(const std::string& directory) {
#if defined(__linux__) && !USE_DESKTOP
    if (directory.empty()) return;
    const auto cmd = "/usr/bin/timeout 25 /usr/lib/marauder/radio-inventory --session " + directory + " --release";
    if (std::system(cmd.c_str()) != 0)
        std::fputs("Marauder: radio cleanup incomplete\n", stderr);
    rmdir(directory.c_str());
#endif
}

RadioInventory read_radios(std::string id, bool enable, const std::string& directory,
                           bool restore_saved) {
#if !defined(__linux__) || USE_DESKTOP
    (void)restore_saved;
    return {"Device radios unavailable", {}};
#else
    std::string command = "/usr/bin/timeout 20 /usr/bin/python3 -I /usr/lib/marauder/radio-inventory";
    if (directory.empty()) return {"Radio session unavailable", {}};
    command += " --session " + directory;
    if (id.empty()) command += restore_saved ? " --restore" : " --list";
    else {
        if (id.size() != 64 || id.find_first_not_of("0123456789abcdef") != std::string::npos)
            return {"Invalid device", {}};
        command += " " + id + (enable ? " on" : " off");
    }
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) return {"Inventory unavailable", {}};
    RadioInventory result{"Inventory unavailable", {}};
    char buffer[2048];
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        std::string line(buffer);
        line.erase(line.find_last_not_of("\r\n") + 1);
        std::istringstream row(line);
        std::vector<std::string> fields;
        for (std::string field; std::getline(row, field, '\t');) fields.push_back(field);
        if (fields.size() == 2 && fields[0] == "status") result.message = fields[1];
        if (fields.size() == 9 && fields[0] == "radio")
            result.devices.push_back({fields[1], fields[2], fields[3], fields[4],
                                      fields[5], fields[6], fields[7], fields[8]});
    }
    if (pclose(pipe) != 0) return {"Inventory unavailable", {}};
    const auto catalog = wireless::enumerate();
    for (auto& device : result.devices) {
        if (device.kind != "WiFi") continue;
        for (const auto& adapter : catalog.adapters) {
            if (adapter.interface_name != device.name) continue;
            if (!adapter.manufacturer.empty() || !adapter.product_name.empty())
                device.product = adapter.display_name();
            device.bands = adapter.bands;
            break;
        }
    }
    return result;
#endif
}
}
