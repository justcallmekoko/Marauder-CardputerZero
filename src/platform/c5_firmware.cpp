// SPDX-License-Identifier: AGPL-3.0-only
#include "c5_firmware.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace platform::c5firmware {
namespace {
bool safe(const std::string& value) {
    if (value.empty() || value.size() > 120) return false;
    for (char ch : value)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-' || ch == '/')) return false;
    return true;
}
}
Result run(const std::string& operation, const std::string& target,
           const std::string& version, const std::string& port, const std::string& mode) {
#if defined(__linux__) && !USE_DESKTOP
    if ((operation != "status" && operation != "check" && operation != "download" && operation != "flash") ||
        (target != "jcmk-c5-wardriver" && target != "lilygo-t-dongle-c5") ||
        (!version.empty() && !safe(version)) || (!port.empty() && !safe(port)) ||
        (!mode.empty() && mode != "full" && mode != "app"))
        return {"error", "Invalid C5 operation"};
    std::string command = "/usr/lib/marauder/c5-wardriver-flash " + operation + " --target " + target;
    if (!version.empty()) command += " --version " + version;
    if (!port.empty()) command += " --port " + port;
    if (!mode.empty()) command += " --mode " + mode;
    command += " 2>&1";
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) return {"error", "Could not start C5 firmware tool"};
    Result result;
    std::array<char, 256> line{};
    while (std::fgets(line.data(), line.size(), pipe)) {
        std::string value(line.data());
        while (!value.empty() && (value.back() == '\n' || value.back() == '\r')) value.pop_back();
        const auto separator = value.find(' ');
        if (separator == std::string::npos) continue;
        const auto key = value.substr(0, separator);
        value.erase(0, separator + 1);
        if (key == "STATE") result.state = value;
        else if (key == "MESSAGE") result.message = value;
        else if (key == "LATEST") result.latest = value;
        else if (key == "VERSION") result.version = value;
        else if (key == "CACHED" && result.cached.size() < 20) result.cached.push_back(value);
        else if (key == "PORT" && result.ports.size() < 16) result.ports.push_back(value);
    }
    const int code = pclose(pipe);
    if (code != 0 || result.state.empty()) result.state = "error";
    if (result.state == "error" && result.message.empty()) result.message = "C5 firmware operation failed";
    return result;
#else
    (void)operation; (void)target; (void)version; (void)port; (void)mode;
    return {"unavailable", "C5 flashing runs on Cardputer Zero"};
#endif
}
std::string progress() {
#if defined(__linux__) && !USE_DESKTOP
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path root;
    if (xdg && *xdg) root = xdg;
    else if (home && *home) root = std::filesystem::path(home) / ".local/share";
    else return {};
    std::ifstream file(root / "marauder/c5-wardriver/progress.txt");
    std::string line;
    std::getline(file, line);
    return line.substr(0, 120);
#else
    return {};
#endif
}
}
