// SPDX-License-Identifier: AGPL-3.0-only
#include "cluster_pn.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>

int main() {
    char directory[] = "/tmp/marauder-pn-XXXXXX";
    const char* root = mkdtemp(directory);
    assert(root);
    const auto file = std::filesystem::path(root) / "cluster-tx-pn";
    uint64_t last{};
    {
        platform::cluster::PacketNumbers numbers(file, 4);
        const auto first = numbers.next();
        assert(first > 0 && first < (uint64_t{1} << 48));
        assert(numbers.next() == first + 1);
        assert(numbers.next() == first + 2);
        assert(numbers.next() == first + 3);
        last = numbers.next(); // Reserve another block before reusing a nonce.
        assert(last >= first + 4);
    }
    struct stat info{};
    assert(stat(file.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    {
        platform::cluster::PacketNumbers restarted(file, 4);
        assert(restarted.next() > last);
    }
    {
        std::ofstream damaged(file, std::ios::trunc);
        damaged << "bad";
    }
    platform::cluster::PacketNumbers damaged(file, 4);
    assert(damaged.next() == 0); // Fail closed when the highwater is unreadable.
    std::filesystem::remove_all(root);
}
