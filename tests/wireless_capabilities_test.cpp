/*
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include "wireless_capabilities.h"

#include <cassert>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

using platform::wireless::CapabilityState;
using platform::wireless::monitor_mode_from_iw_phy_info;

namespace {
volatile sig_atomic_t alarm_hits = 0;
void alarm_handler(int) { ++alarm_hits; }

std::filesystem::path script_path(const char* name) {
    return std::filesystem::temp_directory_path() /
        (std::string("marauder-iw-") + name + '-' + std::to_string(getpid()));
}

void write_script(const std::filesystem::path& path, const std::string& body) {
    { std::ofstream out(path); assert(out); out << "#!/bin/sh\n" << body; }
    assert(chmod(path.c_str(), 0700) == 0);
}
}

int main() {
    const char* supported = R"(Wiphy phy1
	Supported interface modes:
		 * managed
		 * AP
		 * monitor
	Band 1:
)";
    const char* unsupported = R"(Wiphy phy0
	Supported interface modes:
		 * managed
		 * AP
	Band 1:
)";
    assert(monitor_mode_from_iw_phy_info(supported) == CapabilityState::Supported);
    assert(monitor_mode_from_iw_phy_info(unsupported) == CapabilityState::Unsupported);
    assert(monitor_mode_from_iw_phy_info("Wiphy phy2\n") == CapabilityState::Unknown);
    assert(monitor_mode_from_iw_phy_info("Supported interface modes:\n") == CapabilityState::Unknown);
    assert(platform::wireless::frequency_bands("* 2412.0 MHz [1]\n* 5180.0 MHz [36]") == "2.4 / 5 GHz");
    assert(platform::wireless::frequency_bands("* 5955 MHz [1]") == "6 GHz");

    const auto writer = script_path("writer");
    write_script(writer, "while :; do printf '0123456789012345678901234567890123456789012345678901234567890123'; done\n");
    const auto started = std::chrono::steady_clock::now();
    const auto overflow = platform::wireless::probe_monitor_mode_with_binary("phy0", writer.string());
    assert(overflow.state == CapabilityState::Unknown);
    assert(overflow.note == "PHY query output exceeded 256 KiB; radio unchanged");
    assert(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
    std::filesystem::remove(writer);

    const auto term_exit = script_path("term-exit");
    write_script(term_exit, "trap 'exit 0' TERM\nwhile :; do :; done\n");
    platform::wireless::BoundedProbeTestPeer reaped_peer;
    reaped_peer.fail_group_signal = true;
    const auto reaped = platform::wireless::probe_monitor_mode_with_binary_for_test(
        "phy0", term_exit.string(), reaped_peer);
    assert(reaped.state == CapabilityState::Unknown);
    assert(reaped.note == "PHY query timed out; radio unchanged");
    assert(reaped_peer.direct_term_signals == 1);
    assert(reaped_peer.direct_kill_signals == 0); // TERM ended it; direct fallback stopped.
    assert(reaped_peer.group_signals_after_ownership_loss == 0);
    assert(reaped_peer.direct_signals_after_ownership_loss == 0);
    std::filesystem::remove(term_exit);

    const auto direct_stubborn = script_path("direct-stubborn");
    write_script(direct_stubborn, "trap '' TERM\nwhile :; do :; done\n");
    platform::wireless::BoundedProbeTestPeer live_peer;
    live_peer.fail_group_signal = true;
    const auto killed = platform::wireless::probe_monitor_mode_with_binary_for_test(
        "phy0", direct_stubborn.string(), live_peer);
    assert(killed.state == CapabilityState::Unknown);
    assert(killed.note == "PHY query timed out; radio unchanged");
    assert(live_peer.direct_term_signals == 1);
    assert(live_peer.direct_kill_signals == 1); // Still-owned child required fallback.
    assert(live_peer.group_signals_after_ownership_loss == 0);
    assert(live_peer.direct_signals_after_ownership_loss == 0);
    std::filesystem::remove(direct_stubborn);

    const auto pid_file = script_path("descendant-pid");
    const auto stubborn = script_path("stubborn");
    write_script(stubborn, "trap '' TERM\n(trap '' TERM; while :; do sleep 1; done) &\n"
                           "echo $! > '" + pid_file.string() + "'\n"
                           "while :; do sleep 1; done\n");
    struct sigaction action{};
    action.sa_handler = alarm_handler;
    sigemptyset(&action.sa_mask);
    assert(sigaction(SIGALRM, &action, nullptr) == 0);
    itimerval timer{{0, 10000}, {0, 10000}};
    assert(setitimer(ITIMER_REAL, &timer, nullptr) == 0);
    const auto stubborn_started = std::chrono::steady_clock::now();
    platform::wireless::BoundedProbeTestPeer descendant_peer;
    const auto timed = platform::wireless::probe_monitor_mode_with_binary_for_test(
        "phy0", stubborn.string(), descendant_peer);
    itimerval stop{};
    assert(setitimer(ITIMER_REAL, &stop, nullptr) == 0);
    assert(alarm_hits > 0);
    assert(timed.state == CapabilityState::Unknown);
    assert(timed.note == "PHY query timed out; radio unchanged");
    assert(descendant_peer.group_signals_after_ownership_loss == 0);
    assert(descendant_peer.direct_signals_after_ownership_loss == 0);
    assert(std::chrono::steady_clock::now() - stubborn_started < std::chrono::seconds(3));
    std::ifstream pid_input(pid_file);
    pid_t descendant{};
    assert(pid_input >> descendant);
    bool gone = false;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        if (kill(descendant, 0) < 0 && errno == ESRCH) { gone = true; break; }
        std::ifstream stat("/proc/" + std::to_string(descendant) + "/stat");
        std::string pid_text, command;
        char state{};
        if (!(stat >> pid_text >> command >> state) || state == 'Z') { gone = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(gone);
    std::filesystem::remove(stubborn);
    std::filesystem::remove(pid_file);
    return 0;
}
