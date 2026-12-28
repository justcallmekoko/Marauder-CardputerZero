// SPDX-License-Identifier: AGPL-3.0-only
#include "gnss_power.h"
#include <cstdio>
#include <string>
#include <utility>

#if defined(__linux__) && !USE_DESKTOP
#include <sys/wait.h>
#endif

namespace platform::gps {
PowerResult prepare_backup() {
#if defined(__linux__) && !USE_DESKTOP
    // The command is constant: no device ID or other user input reaches a shell.
    FILE* pipe = popen("/usr/bin/timeout 12 /usr/bin/python3 -I /usr/lib/marauder/gnss-power backup 2>&1", "r");
    if (!pipe) return {false, "Could not start GNSS backup helper"};
    std::string reply;
    char chunk[128]{};
    while (reply.size() < 320 && fgets(chunk, sizeof(chunk), pipe)) reply += chunk;
    const int status = pclose(pipe);
    while (!reply.empty() && (reply.back() == '\n' || reply.back() == '\r')) reply.pop_back();
    if (reply.empty()) reply = "GNSS backup helper failed";
    return {status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0, std::move(reply)};
#else
    return {false, "GNSS backup requires a Cardputer Zero"};
#endif
}
}
