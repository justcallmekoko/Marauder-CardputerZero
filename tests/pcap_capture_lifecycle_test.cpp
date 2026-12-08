// SPDX-License-Identifier: AGPL-3.0-only
#include "pcap_capture.h"
#include <algorithm>
#include <cassert>
#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <thread>
#include <utility>
#include <sys/socket.h>
#include <unistd.h>

namespace {
std::vector<uint8_t> key_frame(const std::array<uint8_t, 6>& ap,
                               const std::array<uint8_t, 6>& station,
                               unsigned info, bool from_ap, unsigned replay, bool pmkid = false) {
    std::vector<uint8_t> frame{0, 0, 13, 0, 0x28, 0, 0, 0, 0x6c, 0x09, 0, 0, 0xd0};
    frame.resize(13 + 24, 0);
    frame[13] = 0x08;
    frame[14] = from_ap ? 0x02 : 0x01;
    for (int i = 0; i < 6; ++i) {
        frame[13 + 4 + i] = from_ap ? station[i] : ap[i];
        frame[13 + 10 + i] = from_ap ? ap[i] : station[i];
        frame[13 + 16 + i] = ap[i];
    }
    frame.insert(frame.end(), {0xAA, 0xAA, 0x03, 0, 0, 0, 0x88, 0x8E});
    frame.resize(13 + 24 + 8 + 99, 0);
    const auto key = 13 + 24 + 8;
    frame[key] = 2; frame[key + 1] = 3; frame[key + 3] = 95; frame[key + 4] = 2;
    frame[key + 5] = static_cast<uint8_t>(info >> 8);
    frame[key + 6] = static_cast<uint8_t>(info);
    frame[key + 16] = static_cast<uint8_t>(replay);
    for (int i = 0; i < 32; ++i) frame[key + 17 + i] = static_cast<uint8_t>(i + 1);
    if (pmkid) {
        frame.insert(frame.end(), {0xdd, 20, 0x00, 0x0f, 0xac, 4,
                                   1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16});
        frame[key + 2] = 0; frame[key + 3] = 117;
        frame[key + 97] = 0; frame[key + 98] = 22;
    }
    return frame;
}
}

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
            const auto files = platform::pcap::list_files();
            assert(files.size() == 1 && files[0].category == platform::pcap::Category::Raw);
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
        const std::array<std::pair<const char*, platform::pcap::Category>, 3> samples{{
            {"ap_102030405060_test.pcap", platform::pcap::Category::AccessPoint},
            {"station_223344556677_test.pcap", platform::pcap::Category::Station},
            {"imported_test.pcap", platform::pcap::Category::Other},
        }};
        for (const auto& sample : samples) {
            const auto path = capture_root / sample.first;
            platform::pcap::Writer writer;
            assert(writer.open(path) && writer.close());
        }
        const auto files = platform::pcap::list_files();
        assert(files.size() == samples.size());
        for (const auto& sample : samples) {
            const auto found = std::find_if(files.begin(), files.end(), [&](const auto& file) {
                return file.name == sample.first;
            });
            assert(found != files.end() && found->category == sample.second);
            std::filesystem::remove(capture_root / sample.first);
        }
    }
    {
        int sockets[2]{};
        assert(socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sockets) == 0);
        const std::array<uint8_t, 6> ap{{0x10,0x20,0x30,0x40,0x50,0x60}};
        const std::array<uint8_t, 6> first{{0x22,0x33,0x44,0x55,0x66,0x77}};
        const std::array<uint8_t, 6> second{{0x32,0x43,0x54,0x65,0x76,0x87}};
        platform::pcap::Capture capture;
        assert(capture.start(sockets[1], 0, {platform::pcap::Scope::Handshake,
            "10:20:30:40:50:60", 2412, "22:33:44:55:66:77"}).empty());
        const auto path = capture.path();
        const auto first_epoch = capture.target_epoch();
        const auto m1_first = key_frame(ap, first, 0x008A, true, 5, true);
        assert(write(sockets[0], m1_first.data(), m1_first.size()) == static_cast<ssize_t>(m1_first.size()));
        usleep(200000);
        assert(capture.frames() == 1 && capture.handshake_seen_mask() == 1);
        auto initial = capture.handshake_target_summary();
        assert(initial.pmkid_seen && initial.pmkid_frames == 1 && capture.pmkid_frames() == 1);
        assert(capture.switch_handshake_target("32:43:54:65:76:87"));
        assert(capture.path() == path && capture.target_epoch() == first_epoch + 1);
        assert(capture.frames() == 1 && capture.handshake_seen_mask() == 0);
        const auto switched = capture.handshake_target_summary();
        assert(switched.station == "32:43:54:65:76:87" && switched.epoch == first_epoch + 1);
        assert(switched.seen_mask == 0 && !switched.complete && switched.frames == 1);
        assert(!switched.pmkid_seen && switched.pmkid_frames == 1);
        const auto inactive_m2 = key_frame(ap, first, 0x010A, false, 5);
        assert(write(sockets[0], inactive_m2.data(), inactive_m2.size()) == static_cast<ssize_t>(inactive_m2.size()));
        const auto m1_second = key_frame(ap, second, 0x008A, true, 8);
        assert(write(sockets[0], m1_second.data(), m1_second.size()) == static_cast<ssize_t>(m1_second.size()));
        usleep(250000);
        assert(capture.frames() == 3 && capture.handshake_seen_mask() == 1);
        assert(capture.filter().station == "32:43:54:65:76:87");
        for (const auto& packet : {key_frame(ap, second, 0x010A, false, 8),
                                   key_frame(ap, second, 0x03CA, true, 9),
                                   key_frame(ap, second, 0x030A, false, 9)})
            assert(write(sockets[0], packet.data(), packet.size()) == static_cast<ssize_t>(packet.size()));
        usleep(250000);
        assert(capture.handshake_complete() && capture.handshake_seen_mask() == 0x0f);
        assert(capture.handshake_completion_target() == "32:43:54:65:76:87");
        const auto completed = capture.handshake_target_summary();
        assert(completed.complete && completed.completion_station == completed.station);
        assert(completed.completion_epoch == completed.epoch && completed.frames == 6);
        assert(!completed.pmkid_seen && completed.pmkid_frames == 1);
        const auto completion_epoch = capture.target_epoch();
        assert(!capture.switch_handshake_target("22:33:44:55:66:77"));
        assert(capture.target_epoch() == completion_epoch);
        const auto result = capture.finalize();
        assert(result.ok && result.path != path && result.frames == 6);
        assert(std::filesystem::path(result.path).filename().string().rfind("handshake_complete_", 0) == 0);
        const auto legacy = capture_root / "handshake_102030405060_legacy.pcap";
        std::filesystem::copy_file(result.path, legacy);
        const auto files = platform::pcap::list_files();
        assert(files.size() == 2);
        for (const auto& file : files)
            assert(file.category == platform::pcap::Category::Handshake &&
                   file.handshake == platform::pcap::HandshakeStatus::Complete);
        std::filesystem::remove(legacy); std::filesystem::remove(result.path); close(sockets[0]);
    }
    {
        int sockets[2]{};
        assert(socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sockets) == 0);
        const std::array<uint8_t, 6> ap{{0x10,0x20,0x30,0x40,0x50,0x60}};
        const std::array<uint8_t, 6> selected{{0x22,0x33,0x44,0x55,0x66,0x77}};
        const std::array<uint8_t, 6> natural{{0x32,0x43,0x54,0x65,0x76,0x87}};
        platform::pcap::Capture capture;
        assert(capture.start(sockets[1], 0, {platform::pcap::Scope::Handshake,
            "10:20:30:40:50:60", 2412, "22:33:44:55:66:77"}).empty());
        for (const auto& packet : {key_frame(ap, natural, 0x008A, true, 5, true),
                                   key_frame(ap, natural, 0x010A, false, 5),
                                   key_frame(ap, selected, 0x03CA, true, 6),
                                   key_frame(ap, selected, 0x030A, false, 6)})
            assert(write(sockets[0], packet.data(), packet.size()) == static_cast<ssize_t>(packet.size()));
        usleep(300000);
        assert(!capture.handshake_complete()); // Different clients cannot complete one exchange.
        for (const auto& packet : {key_frame(ap, natural, 0x03CA, true, 6),
                                   key_frame(ap, natural, 0x030A, false, 6)})
            assert(write(sockets[0], packet.data(), packet.size()) == static_cast<ssize_t>(packet.size()));
        usleep(200000);
        const auto summary = capture.handshake_target_summary();
        assert(summary.complete && summary.completion_station == "32:43:54:65:76:87");
        assert(summary.frames == 6 && summary.eapol_frames == 6 && summary.pmkid_frames == 1);
        assert(summary.seen_mask == 0x0c && !summary.pmkid_seen && !summary.target_complete);
        assert(!capture.switch_handshake_target("32:43:54:65:76:87"));
        const auto result = capture.finalize();
        assert(result.ok && result.frames == 6);
        assert(std::filesystem::path(result.path).filename().string().rfind("handshake_complete_", 0) == 0);
        std::filesystem::remove(result.path); close(sockets[0]);
    }
    {
        int sockets[2]{};
        assert(socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sockets) == 0);
        const std::array<uint8_t, 6> ap{{0x10,0x20,0x30,0x40,0x50,0x60}};
        const std::array<uint8_t, 6> station{{0x22,0x33,0x44,0x55,0x66,0x77}};
        platform::pcap::Capture capture;
        assert(capture.start(sockets[1], 0, {platform::pcap::Scope::Handshake,
            "10:20:30:40:50:60", 2412, "22:33:44:55:66:77"}).empty());
        const auto m1 = key_frame(ap, station, 0x008A, true, 5);
        assert(write(sockets[0], m1.data(), m1.size()) == static_cast<ssize_t>(m1.size()));
        usleep(200000);
        const auto result = capture.finalize();
        assert(result.ok && !capture.handshake_complete());
        const auto files = platform::pcap::list_files();
        assert(files.size() == 1 && files[0].category == platform::pcap::Category::Handshake &&
               files[0].handshake == platform::pcap::HandshakeStatus::NotSeen);
        std::filesystem::remove(result.path); close(sockets[0]);
    }
    {
        int sockets[2]{};
        assert(socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sockets) == 0);
        const std::array<uint8_t, 6> ap{{0x10,0x20,0x30,0x40,0x50,0x60}};
        const std::array<uint8_t, 6> first{{0x22,0x33,0x44,0x55,0x66,0x77}};
        const auto old_station_m1 = key_frame(ap, first, 0x008A, true, 5);
        platform::pcap::Capture capture;
        assert(capture.start(sockets[1], 0, {platform::pcap::Scope::Handshake,
            "10:20:30:40:50:60", 2412, "22:33:44:55:66:77"}).empty());
        std::atomic<bool> sending{true};
        std::thread sender([&] {
            while (sending) {
                (void)write(sockets[0], old_station_m1.data(), old_station_m1.size());
                usleep(1000);
            }
        });
        usleep(20000);
        assert(capture.switch_handshake_target("32:43:54:65:76:87"));
        const auto committed_before_return = capture.frames();
        usleep(30000);
        sending = false;
        sender.join();
        usleep(200000);
        assert(capture.frames() > committed_before_return);
        const auto result = capture.finalize();
        assert(result.ok && result.frames > committed_before_return);
        std::filesystem::remove(result.path); close(sockets[0]);
    }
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
