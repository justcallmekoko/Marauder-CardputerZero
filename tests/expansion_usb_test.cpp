// SPDX-License-Identifier: AGPL-3.0-only
#include "expansion_usb.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

#define require(condition) do { \
    if (!(condition)) throw std::runtime_error("Expansion USB state test failed at line " + \
                                               std::to_string(__LINE__)); \
} while (false)

char state(const fs::path& path) {
    std::ifstream input(path);
    char value{};
    input >> value;
    return value;
}

int main() {
    char directory[] = "/tmp/marauder-expansion-usb-XXXXXX";
    const auto* created = mkdtemp(directory);
    require(created != nullptr);
    const fs::path root(created);
    const auto mux = root / "mux";
    const auto power = root / "power";
    {
        std::ofstream(mux) << "0\n";
        std::ofstream(power) << "0\n";
        platform::ExpansionUsbSession session(mux.string(), power.string());
        require(session.available());
        require(session.apply(true));
        require(session.usb_enabled() && state(mux) == '1' && state(power) == '1');
        require(session.apply(false));
        require(!session.usb_enabled() && state(mux) == '0' && state(power) == '1');
        require(session.apply(true));
    }
    require(state(mux) == '0' && state(power) == '0');
    {
        std::ofstream(mux) << "1\n";
        std::ofstream(power) << "255\n"; // M5's LED readback can report 255 despite max_brightness=1.
        platform::ExpansionUsbSession session(mux.string(), power.string());
        require(session.apply(false));
        require(state(mux) == '0' && state(power) == '2');
    }
    require(state(mux) == '1' && state(power) == '2');
    {
        std::ofstream(mux) << "0\n";
        platform::ExpansionUsbSession session(mux.string(), power.string());
        require(session.apply(true));
        require(state(mux) == '1' && state(power) == '2');
    }
    require(state(mux) == '0' && state(power) == '2');
    {
        platform::ExpansionUsbSession missing(mux.string(), (root / "missing").string());
        require(!missing.available());
        require(!missing.apply(true));
        require(state(mux) == '0');
    }
    fs::remove_all(root);
}
