// SPDX-License-Identifier: AGPL-3.0-only
#include "radio_power.h"
#include "find_my_sound_progress.h"
#include <cassert>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <cerrno>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {
struct MonitorSessionTestPeer {
    static void attach(MonitorSession& session, int socket) { session.channel_ = socket; }
    static int channel(const MonitorSession& session) { return session.channel_; }
    static void attach_child(MonitorSession& session, int child) { session.child_ = child; }
    static void bind_identity(MonitorSession& session, MonitorIdentity identity) {
        session.identity_ = std::move(identity);
        ++session.generation_;
    }
    static std::string request(MonitorSession& session, const std::string& command, int timeout_ms) {
        return session.request_line(command, timeout_ms);
    }
};
struct BluetoothFindMySoundSessionTestPeer {
    static void attach(BluetoothFindMySoundSession& session, int socket, int child) {
        session.socket_ = socket;
        session.child_ = child;
    }
    static std::string ingest(BluetoothFindMySoundSession& session, std::string_view bytes) {
        return session.ingest_output(bytes);
    }
    static const std::string& terminal(const BluetoothFindMySoundSession& session) {
        return session.terminal_status_;
    }
};
}

namespace {
void send_all(int socket, const std::string& value) {
    std::size_t offset{};
    while (offset < value.size()) {
        const auto count = send(socket, value.data() + offset, value.size() - offset, MSG_NOSIGNAL);
        assert(count > 0);
        offset += static_cast<std::size_t>(count);
    }
}

template <typename Request>
void expect_exchange(const std::string& expected_command, const std::string& reply,
                     const std::string& expected_reply, Request request) {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    platform::MonitorSession session;
    platform::MonitorSessionTestPeer::attach(session, sockets[0]);
    std::thread helper([&] {
        std::string command;
        char buffer[37];
        while (command.size() < expected_command.size()) {
            const auto count = recv(sockets[1], buffer, sizeof(buffer), 0);
            assert(count > 0);
            command.append(buffer, static_cast<std::size_t>(count));
        }
        assert(command == expected_command);
        for (const char byte : reply) send_all(sockets[1], std::string(1, byte));
    });
    assert(request(session) == expected_reply);
    helper.join();
    close(sockets[1]);
}

void test_reply_parser() {
    unsigned seconds{}, frames{};
    assert(platform::parse_attack_grant("ATTACK 300 4096", seconds, frames));
    assert(seconds == 300 && frames == 4096);
    for (const auto* invalid : {"ATTACK 0300 4096", "ATTACK +300 4096", "ATTACK 300 04096",
                                "ATTACK 300 4096 ", "ATTACK 301 1", "ATTACK 1 4097",
                                "ATTACK 42949672960 1"})
        assert(!platform::parse_attack_grant(invalid, seconds, frames));
    unsigned accepted = 99;
    bool partial = true;
    assert(platform::parse_transmit_reply("SENT 3", 3, accepted, partial));
    assert(accepted == 3 && !partial);
    assert(platform::parse_transmit_reply("PARTIAL 0", 3, accepted, partial));
    assert(accepted == 0 && partial);
    for (const auto* invalid : {"", "SENT ", "SENT 03", "SENT +3", "SENT 2", "SENT 42949672960",
                                "PARTIAL 3", "PARTIAL -1", "PARTIAL 1x", "OTHER 3"}) {
        assert(!platform::parse_transmit_reply(invalid, 3, accepted, partial));
    }
    assert(!platform::parse_transmit_reply("SENT 4097", 4097, accepted, partial));
    for (const auto* recoverable : {"Monitor session unavailable", "Monitor request unavailable",
                                    "Monitor helper disconnected", "Transmit helper timeout",
                                    "Monitor capture unavailable"})
        assert(platform::MonitorSession::recoverable_control_failure(recoverable));
    for (const auto* terminal : {"Channel 2412 unavailable", "Monitor unsupported",
                                 "Driver rejected channel", "Monitor capture protocol error"})
        assert(!platform::MonitorSession::recoverable_control_failure(terminal));
}

void test_all_commands_share_transport() {
    expect_exchange("2412\n", "Channel 2412\n", "Channel 2412",
                    [](auto& session) { return session.tune(2412); });
    expect_exchange("BEGIN_ATTACK 300 4096\n", "ATTACK READY\n", "ATTACK READY",
                    [](auto& session) { return session.begin_attack(300, 4096); });
    expect_exchange("BEGIN_HANDSHAKE 120 1440\n", "ATTACK 120 1440\n", "ATTACK 120 1440",
                    [](auto& session) { return session.begin_handshake(); });
    expect_exchange("RENEW_HANDSHAKE 120 1440\n", "ATTACK 120 1440\n", "ATTACK 120 1440",
                    [](auto& session) { return session.renew_handshake(); });
    expect_exchange("FINISH_HANDSHAKE\n", "ATTACK ENDED\n", "ATTACK ENDED",
                    [](auto& session) { return session.finish_handshake(); });
    expect_exchange("END_ATTACK\n", "ATTACK ENDED\n", "ATTACK ENDED",
                    [](auto& session) { return session.end_attack(); });
    expect_exchange("DEAUTH 02:00:00:00:00:01 ff:ff:ff:ff:ff:ff 3\n", "SENT 6\n", "SENT 6",
                    [](auto& session) { return session.deauthenticate("02:00:00:00:00:01", "FF:FF:FF:FF:FF:FF", 3); });
    expect_exchange("HANDSHAKE_DEAUTH 02:00:00:00:00:01 02:00:00:00:00:02 3\n",
                    "SENT 6\n", "SENT 6", [](auto& session) {
                        return session.handshake_deauthenticate("02:00:00:00:00:01",
                                                                "02:00:00:00:00:02", 3);
                    });
    expect_exchange("HANDSHAKE_DEAUTH 02:00:00:00:00:01 ff:ff:ff:ff:ff:ff 3\n",
                    "SENT 3\n", "SENT 3", [](auto& session) {
                        return session.handshake_deauthenticate("02:00:00:00:00:01",
                                                                "FF:FF:FF:FF:FF:FF", 3);
                    });
    expect_exchange("CSA 02:00:00:00:00:01 2412 2437 100 1 74657374 3\n", "SENT 12\n", "SENT 12",
                    [](auto& session) { return session.channel_switch("02:00:00:00:00:01", "test", 2412, 2437, 100, 1, 3); });

    platform::MonitorSession unavailable;
    assert(unavailable.begin_attack(301, 1) == "Invalid attack window");
    assert(unavailable.begin_attack(1, 4097) == "Invalid attack window");
#if USE_DESKTOP
    assert(unavailable.tune(2412) == "Monitor request unavailable");
    assert(unavailable.deauthenticate("02:00:00:00:00:01", "ff:ff:ff:ff:ff:ff", 3) ==
           "Transmit request unavailable");
    assert(unavailable.channel_switch("02:00:00:00:00:01", "test", 2412, 2437, 100, 1, 3) ==
           "Transmit request unavailable");
#endif
}

void test_partial_write_completion() {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    int small_buffer = 1024;
    assert(setsockopt(sockets[0], SOL_SOCKET, SO_SNDBUF, &small_buffer, sizeof(small_buffer)) == 0);
    platform::MonitorSession session;
    platform::MonitorSessionTestPeer::attach(session, sockets[0]);
    const std::string command(1024 * 1024, 'x');
    const std::string terminated = command + "\n";
    std::thread helper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::size_t received{};
        char buffer[4096];
        while (received < terminated.size()) {
            const auto count = recv(sockets[1], buffer, sizeof(buffer), 0);
            assert(count > 0);
            received += static_cast<std::size_t>(count);
        }
        assert(received == terminated.size());
        send_all(sockets[1], "OK\n");
    });
    assert(platform::MonitorSessionTestPeer::request(session, terminated, 3000) == "OK");
    helper.join();
    close(sockets[1]);
}

void test_timeout_eof_and_overlong_poison() {
    {
        int sockets[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        platform::MonitorSession session;
        platform::MonitorSessionTestPeer::attach(session, sockets[0]);
        const auto start = std::chrono::steady_clock::now();
        assert(platform::MonitorSessionTestPeer::request(session, "WAIT\n", 30) == "Transmit helper timeout");
        assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(500));
        assert(platform::MonitorSessionTestPeer::channel(session) == -1);
        close(sockets[1]);
    }
    {
        int sockets[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        platform::MonitorSession session;
        platform::MonitorSessionTestPeer::attach(session, sockets[0]);
        std::thread helper([&] {
            char command[16];
            assert(recv(sockets[1], command, sizeof(command), 0) > 0);
            close(sockets[1]);
        });
        assert(platform::MonitorSessionTestPeer::request(session, "EOF\n", 500) == "Monitor helper disconnected");
        helper.join();
        assert(platform::MonitorSessionTestPeer::channel(session) == -1);
    }
    {
        int sockets[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        platform::MonitorSession session;
        platform::MonitorSessionTestPeer::attach(session, sockets[0]);
        std::thread helper([&] {
            char command[16];
            assert(recv(sockets[1], command, sizeof(command), 0) > 0);
            send_all(sockets[1], std::string(65, 'x') + "\n");
        });
        assert(platform::MonitorSessionTestPeer::request(session, "LONG\n", 500) == "Monitor helper protocol error");
        helper.join();
        close(sockets[1]);
        assert(platform::MonitorSessionTestPeer::channel(session) == -1);
    }
}

void test_bounded_reap_escalation() {
    int ready[2];
    assert(pipe(ready) == 0);
    const auto child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(ready[0]);
        signal(SIGTERM, SIG_IGN);
        assert(write(ready[1], "R", 1) == 1);
        for (;;) pause();
    }
    close(ready[1]);
    char marker{};
    assert(read(ready[0], &marker, 1) == 1 && marker == 'R');
    close(ready[0]);
    platform::MonitorSession session;
    platform::MonitorSessionTestPeer::attach_child(session, child);
    const auto started = std::chrono::steady_clock::now();
    assert(session.stop() == "Check adapter restore");
    assert(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
    errno = 0;
    assert(kill(child, 0) == -1 && errno == ESRCH);
}

void test_health_detects_dead_helper_and_keeps_identity() {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    const auto child = fork();
    assert(child >= 0);
    if (child == 0) _exit(0);
    platform::MonitorSession session;
    platform::MonitorSessionTestPeer::attach(session, sockets[0]);
    platform::MonitorSessionTestPeer::attach_child(session, child);
    platform::MonitorSessionTestPeer::bind_identity(session, {"mac:02:00:00:00:00:01", "wlan1", "4"});
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto health = session.health();
    assert(!health.ready && !health.child_alive && !health.control_ready);
    assert(health.identity.stable_id == "mac:02:00:00:00:00:01");
    assert(health.identity.ifindex == "4");
    close(sockets[1]);
}

void test_recovery_policy_and_generation() {
    const platform::MonitorIdentity expected{"mac:02:00:00:00:00:01", "wlan1", "5",
        "02:00:00:00:00:01", "/sys/devices/usb1/1-1", "/sys/devices/phy1", true};
    platform::MonitorHealth dead{false, false, false, expected, 7};
    using Gate = platform::MonitorRecoveryGate;
    assert(platform::monitor_recovery_gate(expected.stable_id, "mac:02:00:00:00:00:02",
                                            true, false, false, dead, expected) == Gate::StableMismatch);
    assert(platform::monitor_recovery_gate(expected.stable_id, expected.stable_id,
                                            false, true, false, dead, expected) == Gate::ManagedOrConnected);
    assert(platform::monitor_recovery_gate(expected.stable_id, expected.stable_id,
                                            true, false, true, dead, expected) == Gate::Busy);
    assert(platform::monitor_recovery_gate(expected.stable_id, expected.stable_id,
                                            true, false, false, dead, expected) == Gate::Restart);
    dead.ready = true;
    assert(platform::monitor_recovery_gate(expected.stable_id, expected.stable_id,
                                            true, false, true, dead, expected) == Gate::Ready);
    assert(platform::monitor_generation_current(8, 8));
    assert(!platform::monitor_generation_current(7, 8));
}

std::size_t open_fd_count() {
    return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator("/proc/self/fd"),
                                                  std::filesystem::directory_iterator{}));
}

void send_fds(int socket, const std::string& payload_text, const std::vector<int>& fds) {
    std::vector<char> control(CMSG_SPACE(sizeof(int) * fds.size()));
    iovec payload{const_cast<char*>(payload_text.data()), payload_text.size()};
    msghdr message{};
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    if (!fds.empty()) {
        message.msg_control = control.data();
        message.msg_controllen = control.size();
        auto* item = CMSG_FIRSTHDR(&message);
        item->cmsg_level = SOL_SOCKET;
        item->cmsg_type = SCM_RIGHTS;
        item->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
        std::memcpy(CMSG_DATA(item), fds.data(), sizeof(int) * fds.size());
    }
    assert(sendmsg(socket, &message, MSG_NOSIGNAL) == static_cast<ssize_t>(payload_text.size()));
}

platform::MonitorCaptureResult capture_exchange(const std::string& payload, std::size_t fd_count) {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    std::vector<int> read_fds, write_fds;
    for (std::size_t i = 0; i < fd_count; ++i) {
        int pipe_fds[2];
        assert(pipe(pipe_fds) == 0);
        read_fds.push_back(pipe_fds[0]);
        write_fds.push_back(pipe_fds[1]);
    }
    platform::MonitorSession session;
    platform::MonitorSessionTestPeer::attach(session, sockets[0]);
    std::thread helper([&] {
        char command[8]{};
        assert(recv(sockets[1], command, sizeof(command), 0) == 8);
        assert(std::string(command, 8) == "CAPTURE\n");
        send_fds(sockets[1], payload, read_fds);
    });
    auto result = session.capture();
    helper.join();
    for (const auto fd : read_fds) close(fd);
    for (const auto fd : write_fds) close(fd);
    close(sockets[1]);
    return result;
}

void test_capture_descriptor_transport() {
    int sockets[2], capture[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    assert(pipe(capture) == 0);
    platform::MonitorSession session;
    platform::MonitorSessionTestPeer::attach(session, sockets[0]);
    std::thread helper([&] {
        char command[8]{};
        assert(recv(sockets[1], command, sizeof(command), 0) == 8);
        assert(std::string(command, 8) == "CAPTURE\n");
        send_fds(sockets[1], "FD\n", {capture[0]});
    });
    const auto result = session.capture();
    assert(result.fd >= 0 && result.error.empty() && !result.recoverable);
    helper.join();
    assert(write(capture[1], "X", 1) == 1);
    char proof{};
    assert(read(result.fd, &proof, 1) == 1 && proof == 'X');
    close(result.fd);
    close(capture[0]); close(capture[1]); close(sockets[1]);

    const auto baseline = open_fd_count();
    const auto malformed = capture_exchange("FD\nextra", 1);
    assert(malformed.fd < 0 && malformed.error == "Monitor capture protocol error");
    assert(open_fd_count() == baseline);
    const auto multiple = capture_exchange("FD\n", 2);
    assert(multiple.fd < 0 && multiple.error == "Monitor capture descriptor count invalid");
    assert(open_fd_count() == baseline);
    const auto truncated = capture_exchange("FD\n", 24);
    assert(truncated.fd < 0 && truncated.error == "Monitor capture control truncated");
    assert(open_fd_count() == baseline);
}

void test_airtag_advertisement_route_is_exact() {
    assert(platform::is_airtag_advertisement("004C:12AABB"));
    assert(platform::is_airtag_advertisement("1234:ABCD,004C:1200"));
    for (const auto* value : {"", "004C:", "004C:02AABB", "004c:12AABB",
                              "004C:12ABC", "004C:12AAGG", "X004C:12AABB"})
        assert(!platform::is_airtag_advertisement(value));

    bool evidence = false;
    evidence = platform::accumulate_airtag_evidence(evidence, "004C:12AABB");
    assert(evidence);
    evidence = platform::accumulate_airtag_evidence(evidence, "");
    assert(evidence); // Later partial scan-response packets cannot clear exact evidence.
    assert(!platform::accumulate_airtag_evidence(false, "004C:02AABB"));
}

void test_findmy_cancellation_status_drain() {
    platform::BluetoothFindMySoundSession session;
    assert(platform::BluetoothFindMySoundSessionTestPeer::ingest(
        session, "progress\tSubmitting AirTag sound command\nstatus\tAirTag command sub")==
        "Submitting AirTag sound command");
    assert(platform::BluetoothFindMySoundSessionTestPeer::ingest(
        session, "mission uncertain: cancellation requested\n").empty());
    const auto uncertain = platform::BluetoothFindMySoundSessionTestPeer::terminal(session);
    assert(session.last_progress() == "Submitting AirTag sound command");
    assert(platform::is_findmy_submission_uncertain(uncertain));
    assert(platform::is_findmy_submission_uncertain(
        "Cancellation requested after command submission"));
    assert(platform::is_findmy_submission_uncertain(
        "AirTag cleanup failed: reap; AirTag command submission uncertain: terminal ended"));
    assert(platform::findmy_cancel_status(uncertain, false) == uncertain);
    assert(platform::findmy_cancel_status(uncertain, true) == uncertain);
    assert(platform::findmy_cancel_status("Find My sound cancelled", false) ==
           "Find My sound request cancelled");
    assert(platform::findmy_cancel_status("Find My sound cancelled", true) ==
           "Find My sound request timed out");
    assert(platform::findmy_cancel_status("AirTag cleanup failed", false) ==
           "AirTag cleanup failed");
    assert(platform::is_findmy_accepted_status("Accepted AirTag"));
    assert(!platform::is_findmy_accepted_status("Submitted AirTag"));
    assert(!platform::preserve_findmy_stop_status("Accepted AirTag"));
    assert(platform::preserve_findmy_stop_status("AirTag cleanup failed"));
    assert(platform::is_findmy_cleanup_warning(
        "Command accepted; cleanup failed: disconnect refused"));
    assert(platform::is_findmy_cleanup_warning(
        "AirTag command response received; cleanup failed: reap timeout"));
    assert(!platform::is_findmy_cleanup_warning(
        "AirTag cleanup failed: reap; AirTag command failed: rejected"));

    platform::BluetoothFindMySoundSession accepted_session;
    assert(platform::BluetoothFindMySoundSessionTestPeer::ingest(
        accepted_session, "status\tAccepted AirTag\n").empty());
    assert(platform::BluetoothFindMySoundSessionTestPeer::terminal(accepted_session) ==
           "Accepted AirTag");

    platform::BluetoothFindMySoundSession same_chunk;
    assert(platform::BluetoothFindMySoundSessionTestPeer::ingest(
        same_chunk, "progress\tWriting FMNA sound command\n"
                    "status\tSound command failed: target disconnected\n") ==
           "Writing FMNA sound command");
    assert(same_chunk.last_progress() == "Writing FMNA sound command");
    assert(platform::BluetoothFindMySoundSessionTestPeer::terminal(same_chunk) ==
           "Sound command failed: target disconnected");
    assert(model::advance_find_my_sound_stage(model::FindMySoundStage::Connect,
                                               same_chunk.last_progress()) ==
           model::FindMySoundStage::Command);
    assert(!same_chunk.start("invalid", "", "", "", false));
    assert(same_chunk.last_progress().empty());
}

#if !USE_DESKTOP
void test_findmy_poll_retains_same_cycle_command_progress() {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    const auto child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(sockets[0]);
        send_all(sockets[1],
                 "progress\tWriting FMNA sound command\n"
                 "status\tSound command failed: target disconnected\n");
        close(sockets[1]);
        _exit(1);
    }
    close(sockets[1]);
    platform::BluetoothFindMySoundSession session;
    platform::BluetoothFindMySoundSessionTestPeer::attach(session, sockets[0], child);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    assert(session.poll() == "Sound command failed: target disconnected");
    assert(!session.active());
    assert(session.last_progress() == "Writing FMNA sound command");
    assert(model::advance_find_my_sound_stage(model::FindMySoundStage::Connect,
                                               session.last_progress()) ==
           model::FindMySoundStage::Command);
}

void test_findmy_stop_drains_child_uncertainty() {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    const auto child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(sockets[0]);
        char byte{};
        while (recv(sockets[1], &byte, 1, 0) > 0) {}
        send_all(sockets[1],
                 "progress\tSubmitting AirTag sound command\n"
                 "status\tAirTag command submission uncertain: cancellation requested\n");
        close(sockets[1]);
        _exit(0);
    }
    close(sockets[1]);
    platform::BluetoothFindMySoundSession session;
    platform::BluetoothFindMySoundSessionTestPeer::attach(session, sockets[0], child);
    const auto status = session.stop();
    assert(platform::is_findmy_submission_uncertain(status));
    assert(session.last_progress() == "Submitting AirTag sound command");
    errno = 0;
    assert(kill(child, 0) < 0 && errno == ESRCH); // stop reaped the helper.
}
#endif
}

int main() {
    test_reply_parser();
    test_all_commands_share_transport();
    test_partial_write_completion();
    test_timeout_eof_and_overlong_poison();
    test_bounded_reap_escalation();
    test_health_detects_dead_helper_and_keeps_identity();
    test_recovery_policy_and_generation();
    test_capture_descriptor_transport();
    test_airtag_advertisement_route_is_exact();
    test_findmy_cancellation_status_drain();
#if !USE_DESKTOP
    test_findmy_poll_retains_same_cycle_command_progress();
    test_findmy_stop_drains_child_uncertainty();
#endif
}
