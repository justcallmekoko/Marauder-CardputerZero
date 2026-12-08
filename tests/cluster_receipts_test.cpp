#include "../src/platform/cluster_receipts.h"
#include "../src/platform/cluster_core.h"
#include "../src/platform/gps_log.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

using namespace platform::cluster;

int main() {
    const auto home = std::filesystem::temp_directory_path() /
        ("marauder-cluster-receipts-" + std::to_string(getpid()));
    std::filesystem::create_directories(home);
    assert(setenv("HOME", home.c_str(), 1) == 0);

    Mac pager{}, core_mac{};
    assert(parse_mac("00:13:37:AE:7D:D8", pager));
    assert(parse_mac("FC:22:1C:30:69:5A", core_mac));
    const DurableReceipt persisted{pager, {0x1122334455667788ULL, 7}, Delivery::Status::Persisted};
    const DurableReceipt blocked{pager, {0x1122334455667788ULL, 8},
                                 Delivery::Status::RejectedGeofence};
    std::vector<DurableReceipt> restored;
    {
        ReceiptStore store;
        assert(store.open(restored) && restored.empty());
        assert(store.append(persisted));
        assert(store.append(blocked));
        assert(!store.append({pager, {1, 9}, Delivery::Status::Received}));
    }
    const auto path = platform::gps::Log::directory() / "cluster-receipts.bin";
    struct stat info{};
    assert(stat(path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    {
        ReceiptStore store;
        assert(store.open(restored) && restored.size() == 2);
        assert(restored[0].id.sequence == 7 && restored[1].id.sequence == 8);
        assert(store.append(persisted)); // Newest decision wins after restart.
    }
    {
        ReceiptStore store;
        assert(store.open(restored) && restored.size() == 2);
        Core core(core_mac, 2);
        core.restore_receipts(restored);
        Delivery::Frame observation;
        observation.type = Delivery::Observation;
        observation.id = persisted.id;
        observation.length = 1;
        observation.payload[0] = 'x';
        uint8_t wire[Delivery::MaxFrame]{};
        const auto size = Delivery::encode(observation, wire, sizeof(wire));
        AirFrame frame;
        frame.source = pager;
        frame.destination = core_mac;
        frame.payload.assign(wire, wire + size);
        core.receive(frame, 10);
        Outbound reply;
        assert(core.take_outbound(reply));
        Delivery::Frame ack;
        assert(Delivery::decode(reply.payload.data(), reply.payload.size(), ack));
        assert(ack.status == Delivery::Status::DuplicatePersisted);
    }
    {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        assert(file);
        file.seekp(40 + 6); // Corrupt the geofence slot, not the persisted record.
        file.put('!');
    }
    {
        ReceiptStore store;
        assert(store.open(restored) && restored.size() == 1);
        assert(restored[0].id.sequence == 7);
    }
    {
        ReceiptStore store;
        assert(store.open(restored));
        for (std::size_t i = 0; i <= ReceiptCapacity / 2; ++i)
            assert(store.append({pager, {0x1122334455667788ULL,
                static_cast<uint32_t>(1000 + i)}, Delivery::Status::Persisted}));
    }
    {
        ReceiptStore store;
        assert(store.open(restored) && restored.size() == ReceiptCapacity / 2 + 2);
        Core core(core_mac, 3);
        core.restore_receipts(restored);
        Delivery::Frame observation;
        observation.type = Delivery::Observation;
        observation.id = persisted.id;
        observation.length = 1;
        observation.payload[0] = 'x';
        uint8_t wire[Delivery::MaxFrame]{};
        const auto size = Delivery::encode(observation, wire, sizeof(wire));
        AirFrame frame;
        frame.source = pager;
        frame.destination = core_mac;
        frame.payload.assign(wire, wire + size);
        core.receive(frame, 10);
        Outbound reply;
        assert(core.take_outbound(reply));
        Delivery::Frame ack;
        assert(Delivery::decode(reply.payload.data(), reply.payload.size(), ack));
        assert(ack.status == Delivery::Status::DuplicatePersisted);
    }
    std::filesystem::remove_all(home);
}
