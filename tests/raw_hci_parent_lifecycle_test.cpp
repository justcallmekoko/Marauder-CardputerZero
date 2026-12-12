// SPDX-License-Identifier: AGPL-3.0-only
#include "raw_hci_advertising.h"

#include <iostream>
#include <string>
#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <sys/socket.h>
#include <unistd.h>

namespace platform {
struct BluetoothRawHciSessionTestPeer {
    static void attach(BluetoothRawHciSession& session, int socket, int child) {
        session.socket_ = socket;
        session.child_ = child;
        const auto now = std::chrono::steady_clock::now();
        session.started_ = now;
        session.ready_deadline_ = now + std::chrono::hours(1);
        session.duration_deadline_ = now + std::chrono::hours(1);
        session.absolute_deadline_ = now + std::chrono::hours(1);
        session.requested_seconds_ = 30;
    }
    static void expire_ready(BluetoothRawHciSession& session) {
        session.ready_ = false;
        session.ready_deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    }
    static void expire_duration(BluetoothRawHciSession& session) {
        session.ready_ = true;
        session.duration_deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    }
    static void age_stop(BluetoothRawHciSession& session) {
        session.stopping_ = true;
        session.stop_started_ = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        session.absolute_deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    }
};
}

namespace {
int failures{};
void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "check failed at line " << line << ": " << expression << '\n';
        ++failures;
    }
}
#define CHECK(value) check(static_cast<bool>(value), #value, __LINE__)

std::string drain(platform::BluetoothRawHciSession& session) {
    std::string last;
    for (int attempt = 0; attempt < 100 && session.active(); ++attempt) {
        const auto update = session.poll();
        if (!update.empty()) last = update.message;
        usleep(20000);
    }
    return last;
}
}

int main() {
    // Progress carries the validated data the compact Apple Juice screen needs.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            const char frames[] = "status\tReady\n"
                "progress\t2\t30\t02:44:CF:84:79:5A\t0AFF4C000F05C027112233\n";
            (void)write(ends[1], frames, sizeof(frames) - 1);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            const char terminal[] = "done\t2\trestored\n";
            (void)write(ends[1], terminal, sizeof(terminal) - 1);
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        platform::RawHciPollResult progress;
        for (int attempt = 0; attempt < 50 && progress.kind != platform::RawHciPollKind::Progress; ++attempt) {
            progress = session.poll();
            usleep(20000);
        }
        CHECK(progress.current == 2 && progress.total == 30);
        CHECK(progress.address == "02:44:CF:84:79:5A");
        CHECK(progress.payload == "0AFF4C000F05C027112233");
        session.stop();
        (void)drain(session);
        CHECK(session.restored());
    }

    // Abrupt process death must never be mistaken for a restoration report.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            close(ends[1]);
            _exit(7);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(!session.restored());
        CHECK(message.find("restoration not verified") != std::string::npos);
    }

    // Losing helper output while the child is alive initiates stdin EOF and reap.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            (void)shutdown(ends[1], SHUT_WR);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(message.find("restoration") != std::string::npos);
    }

    // A terminal helper error closes stdin, reaps the helper, and preserves its
    // explicit successful restoration report.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            const char terminal[] = "error\thci\trestored\tcommand failed\n";
            (void)write(ends[1], terminal, sizeof(terminal) - 1);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            close(ends[1]);
            _exit(1);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(session.restored());
        CHECK(message.find("command failed") != std::string::npos);
    }

    // Natural success is also terminal: the parent closes stdin and reaps a helper
    // that waits for that close after reporting restoration.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            const char terminal[] = "done\t0\trestored\n";
            (void)write(ends[1], terminal, sizeof(terminal) - 1);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(session.restored());
        CHECK(message.find("restored") != std::string::npos);
    }

    // Explicit cancellation closes helper stdin but still drains its final report.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            const char terminal[] = "done\t0\trestored\n";
            (void)write(ends[1], terminal, sizeof(terminal) - 1);
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        session.stop();
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(session.restored());
        CHECK(message.find("restored") != std::string::npos);
    }

    // A non-terminal status immediately before process death must not mask the
    // missing restoration report.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            const char status[] = "status\tRestoring\n";
            (void)write(ends[1], status, sizeof(status) - 1);
            close(ends[1]);
            _exit(2);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(!session.restored());
        CHECK(message.find("restoration report") != std::string::npos);
    }

    // A parser violation is sticky: a later valid terminal frame cannot restore
    // trust in the helper stream.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            const char frames[] = "bogus\n" "done\t0\trestored\n";
            (void)write(ends[1], frames, sizeof(frames) - 1);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(!session.restored());
        CHECK(message.find("protocol error") != std::string::npos);
    }

    // No frame is legal after a terminal report, even in the same read.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            const char frames[] = "done\t0\trestored\nstatus\tRestoring\n";
            (void)write(ends[1], frames, sizeof(frames) - 1);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(!session.restored());
        CHECK(message.find("after its terminal") != std::string::npos);
    }

    // Ready and duration deadlines initiate stdin EOF before escalation.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            (void)signal(SIGTERM, SIG_IGN);
            for (;;) pause();
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        platform::BluetoothRawHciSessionTestPeer::expire_ready(session);
        const auto deadline = session.poll();
        CHECK(deadline.kind == platform::RawHciPollKind::Failure);
        CHECK(deadline.message.find("Ready deadline") != std::string::npos);
        platform::BluetoothRawHciSessionTestPeer::age_stop(session);
        (void)session.poll(); // TERM
        platform::BluetoothRawHciSessionTestPeer::age_stop(session);
        const auto message = drain(session); // KILL then reap
        CHECK(!session.active());
        CHECK(message.find("restoration not verified") != std::string::npos);
    }
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            char byte{};
            while (read(ends[1], &byte, 1) > 0) {}
            const char terminal[] = "done\t30\trestored\n";
            (void)write(ends[1], terminal, sizeof(terminal) - 1);
            close(ends[1]);
            _exit(0);
        }
        close(ends[1]);
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        platform::BluetoothRawHciSessionTestPeer::expire_duration(session);
        const auto deadline = session.poll();
        CHECK(deadline.kind == platform::RawHciPollKind::ExpectedStop);
        CHECK(deadline.message.find("bounded duration") != std::string::npos);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(session.restored());
        CHECK(message.find("restored") != std::string::npos);
    }

    // A stopped child cannot consume EOF or TERM; KILL still reaps it.
    {
        int ends[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) == 0);
        const auto child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            close(ends[0]);
            raise(SIGSTOP);
            for (;;) pause();
        }
        close(ends[1]);
        int status{};
        CHECK(waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status));
        platform::BluetoothRawHciSession session;
        platform::BluetoothRawHciSessionTestPeer::attach(session, ends[0], child);
        session.stop();
        platform::BluetoothRawHciSessionTestPeer::age_stop(session);
        (void)session.poll();
        platform::BluetoothRawHciSessionTestPeer::age_stop(session);
        const auto message = drain(session);
        CHECK(!session.active());
        CHECK(message.find("restoration not verified") != std::string::npos);
    }

    return failures == 0 ? 0 : 1;
}
