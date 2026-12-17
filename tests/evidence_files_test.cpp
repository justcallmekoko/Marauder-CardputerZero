// SPDX-License-Identifier: AGPL-3.0-only
#include "evidence_files.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

int main() {
    namespace fs = std::filesystem;
    using namespace platform::evidence;
    const auto root = fs::temp_directory_path() / "marauder-evidence-test";
    fs::remove_all(root);
    fs::create_directories(root);
#if defined(_WIN32)
    _putenv_s("HOME", root.string().c_str());
#else
    setenv("HOME", root.string().c_str(), 1);
#endif
    LanSession source;
    source.created = 123456789;
    source.interface = {"eth0", "192.0.2.4", "255.255.255.0", true};
    source.methods = platform::lan::Arp | platform::lan::Tcp;
    source.snapshot.tested = 4;
    source.snapshot.total = 254;
    source.snapshot.scanning = true;
    source.snapshot.port_scope = "Important services";
    platform::lan::Host host;
    host.ip = "192.0.2.10";
    host.mac = "02:11:22:33:44:55";
    host.discovery = "ARP and TCP";
    host.open_ports = {{22, "SSH"}, {443, "HTTPS"}};
    host.os_hint = "Linux";
    host.os_evidence = "SSH banner";
    host.os_confidence = 60;
    host.ports_scope = "Custom TCP: 22,443";
    host.dns_ptr = "test.local";
    host.advertised_services = {"_ssh._tcp.local"};
    source.snapshot.hosts.push_back(host);
    std::string name, error;
    assert(save_lan(source, name, error));
    const auto files = list(Kind::Lan);
    assert(files.size() == 1 && files[0].partial && files[0].reports == 1);
    LanSession loaded;
    assert(load_lan(name, loaded, error));
    assert(loaded.partial);
    assert(!loaded.snapshot.scanning);
    assert(loaded.interface.name == "eth0");
    assert(loaded.methods == source.methods);
    assert(loaded.snapshot.hosts[0].open_ports[1].number == 443);
    assert(loaded.snapshot.hosts[0].ports_scope == "Custom TCP: 22,443");
    assert(loaded.snapshot.hosts[0].dns_ptr == "test.local");
    assert(!load_lan("../outside.lan", loaded, error));
    {
        std::ifstream archive(directory(Kind::Lan) / name, std::ios::binary);
        std::string older((std::istreambuf_iterator<char>(archive)), std::istreambuf_iterator<char>());
        const auto magic = older.find("MARAUDER_LAN_2");
        assert(magic != std::string::npos);
        older.replace(magic, 14, "MARAUDER_LAN_1");
        const auto scope = older.find("\"Custom TCP: 22,443\" ");
        assert(scope != std::string::npos);
        older.erase(scope, std::string("\"Custom TCP: 22,443\" ").size());
        std::ofstream(directory(Kind::Lan) / "lan-legacy-1.lan", std::ios::binary) << older;
        LanSession legacy;
        assert(load_lan("lan-legacy-1.lan", legacy, error));
        assert(legacy.snapshot.hosts[0].ports_scope.empty());
        assert(legacy.snapshot.hosts[0].open_ports[1].number == 443);
    }
    BleWriter writer;
    assert(writer.start("hci1", error));
    platform::BluetoothObservation report;
    report.address = "02:11:22:33:44:55";
    report.address_type = "random";
    report.rssi = -58;
    report.raw_ad = "02010603ff4c00";
    assert(writer.append(report, error));
    assert(writer.count() == 1);
    const auto ble_name = writer.name();
    writer.stop();
    std::ifstream in(directory(Kind::Bluetooth) / ble_name);
    std::string header, sample;
    std::getline(in, header);
    std::getline(in, sample);
    assert(header.find("hci1") != std::string::npos);
    assert(sample.find("02010603ff4c00") != std::string::npos);
    in.close();
    const auto ble_files = list(Kind::Bluetooth);
    assert(ble_files.size() == 1 && ble_files[0].reports == 1);
    const auto usb = root / "usb";
    fs::create_directory(usb);
    assert(export_to_usb(Kind::Lan, name, usb, error));
    assert(export_to_usb(Kind::Bluetooth, ble_name, usb, error));
    assert(fs::exists(usb / "Marauder" / "lan" / name));
    assert(fs::exists(usb / "Marauder" / "bluetooth" / ble_name));
    fs::remove_all(root);
}
