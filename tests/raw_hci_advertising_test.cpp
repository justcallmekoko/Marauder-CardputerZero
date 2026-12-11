// SPDX-License-Identifier: AGPL-3.0-only
#include "raw_hci_advertising.h"

#include <iostream>
#include <string>

namespace {
int failures{};
void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "check failed at line " << line << ": " << expression << '\n';
        ++failures;
    }
}
#define CHECK(value) check(static_cast<bool>(value), #value, __LINE__)
}

int main() {
    platform::BluetoothAdapterLease first_lease;
    platform::BluetoothAdapterLease competing_lease;
    CHECK(first_lease.acquire(std::string(64, 'a')));
    CHECK(!competing_lease.acquire(std::string(64, 'a')));
    CHECK(competing_lease.acquire(std::string(64, 'b')));
    first_lease.release();
    platform::BluetoothAdapterLease replacement_lease;
    CHECK(replacement_lease.acquire(std::string(64, 'a')));

    platform::RawHciUpdate update;
    CHECK(platform::parse_raw_hci_update("status\tAcquiring", update));
    CHECK(update.kind == platform::RawHciUpdateKind::Status && update.message == "Acquiring");
    CHECK(platform::parse_raw_hci_update("status\tReady", update));
    CHECK(platform::parse_raw_hci_update(
        "progress\t1\t120\t02:44:CF:84:79:5A\t14FF4C00070F000A20AC90857594651AC0A0A86200", update));
    CHECK(update.kind == platform::RawHciUpdateKind::Progress && update.current == 1 &&
          update.total == 120 && update.address == "02:44:CF:84:79:5A");
    CHECK(platform::parse_raw_hci_update("done\t0\trestored", update));
    CHECK(update.kind == platform::RawHciUpdateKind::Done && update.restored);
    CHECK(platform::parse_raw_hci_update("error\trestore\tfailed\tdisable failed", update));
    CHECK(update.kind == platform::RawHciUpdateKind::Error && update.phase == "restore" && !update.restored);
    CHECK(platform::parse_raw_hci_update("error\thci\trestored\tcommand failed", update));
    CHECK(update.kind == platform::RawHciUpdateKind::Error && update.restored);

    CHECK(!platform::parse_raw_hci_update("status\tUnknown", update));
    CHECK(!platform::parse_raw_hci_update("progress\t0\t1\t02:44:CF:84:79:5A\tAA", update));
    CHECK(!platform::parse_raw_hci_update("progress\t01\t1\t02:44:CF:84:79:5A\tAA", update));
    CHECK(!platform::parse_raw_hci_update("progress\t1\t121\t02:44:CF:84:79:5A\tAA", update));
    CHECK(!platform::parse_raw_hci_update("progress\t1\t1\t02:44:cf:84:79:5A\tAA", update));
    CHECK(!platform::parse_raw_hci_update("progress\t1\t1\t02:44:CF:84:79:5A\taa", update));
    CHECK(!platform::parse_raw_hci_update("done\t1\tmaybe", update));
    CHECK(!platform::parse_raw_hci_update("done\t1\tunverified", update));
    CHECK(!platform::parse_raw_hci_update("error\tidentity\trestored", update));
    CHECK(!platform::parse_raw_hci_update("error\tother\tfailed\tmessage", update));
    CHECK(!platform::parse_raw_hci_update("error\thci\trestored\t", update));
    CHECK(!platform::parse_raw_hci_update("error\thci\tfailed\tmessage", update));
    CHECK(!platform::parse_raw_hci_update("error\trestore\trestored\tmessage", update));
    CHECK(!platform::parse_raw_hci_update("raw\t200A", update));
    CHECK(platform::raw_hci_process_exit_message(false, false) ==
          "Raw HCI helper ended before restoration report; restoration not verified");
    CHECK(platform::raw_hci_process_exit_message(true, false).empty());
    CHECK(platform::raw_hci_process_exit_message(true, true).empty());

    return failures == 0 ? 0 : 1;
}
