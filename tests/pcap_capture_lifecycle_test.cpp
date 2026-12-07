// SPDX-License-Identifier: AGPL-3.0-only
#include "pcap_capture.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

int main() {
    char root_template[] = "/tmp/marauder-pcap-life-XXXXXX";
    const char* root = mkdtemp(root_template);
    assert(root);
    setenv("HOME", root, 1);
    const auto capture_root = platform::pcap::directory();
    std::filesystem::create_directories(capture_root);
    const auto victim = capture_root / "victim";
    const auto symlink_path = capture_root / "symlink.pcap.part";
    { std::ofstream out(victim); out << "keep"; }
    assert(symlink(victim.c_str(), symlink_path.c_str()) == 0);
    platform::pcap::Writer unsafe;
    assert(!unsafe.open(symlink_path));
    { std::ifstream in(victim); std::string value; in >> value; assert(value == "keep"); }
    std::filesystem::remove(symlink_path); std::filesystem::remove(victim);
    const auto run = [&](const char* failure) {
        if (failure) setenv("MARAUDER_TEST_PCAP_FAILURE", failure, 1);
        else unsetenv("MARAUDER_TEST_PCAP_FAILURE");
        int sockets[2]{};
        assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        platform::pcap::Capture capture;
        assert(capture.start(sockets[1], 0).empty());
        if (failure && std::string(failure) == "write") {
            const uint8_t packet[]{0, 0, 8, 0, 0, 0, 0, 0};
            assert(write(sockets[0], packet, sizeof(packet)) == static_cast<ssize_t>(sizeof(packet)));
            usleep(200000);
        }
        const auto result = capture.finalize();
        const auto repeated = capture.finalize();
        assert(result.ok == repeated.ok && result.path == repeated.path && result.error == repeated.error);
        close(sockets[0]);
        if (!failure) {
            assert(result.ok && !result.path.empty() && std::filesystem::exists(result.path));
            assert(!std::filesystem::exists(result.path + ".part"));
            std::filesystem::remove(result.path);
        } else {
            assert(!result.ok && result.path.empty() && !result.error.empty());
            for (const auto& item : std::filesystem::directory_iterator(capture_root)) {
                assert(item.path().extension() != ".part");
                assert(item.path().extension() != ".pcap");
            }
        }
    };
    run(nullptr);
    {
        int sockets[2]{};
        assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        platform::pcap::Capture capture;
        assert(capture.start(sockets[1], 0).empty());
        const auto raced = capture.path();
        { std::ofstream out(raced); out << "raced"; }
        const auto result = capture.finalize();
        assert(!result.ok && result.path.empty());
        { std::ifstream in(raced); std::string value; in >> value; assert(value == "raced"); }
        std::filesystem::remove(raced); close(sockets[0]);
    }
    for (const char* failure : {"write", "flush", "fsync", "close", "rename", "dirsync"}) run(failure);
    unsetenv("MARAUDER_TEST_PCAP_FAILURE");
    std::filesystem::remove_all(root);
    return 0;
}
