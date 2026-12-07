// SPDX-License-Identifier: AGPL-3.0-only
#include "radio_power.h"
#include <cassert>
#include <chrono>
#include <cstring>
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
    static std::string request(MonitorSession& session, const std::string& command, int timeout_ms) {
        return session.request_line(command, timeout_ms);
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
}

int main() {
    test_reply_parser();
    test_all_commands_share_transport();
    test_partial_write_completion();
    test_timeout_eof_and_overlong_poison();
    test_bounded_reap_escalation();
}
