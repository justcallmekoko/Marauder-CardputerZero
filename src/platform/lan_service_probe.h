// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <string>
#include <vector>

namespace platform::lan {

struct ServiceInspection {
    std::vector<std::string> lines;
};

ServiceInspection inspect_http_text(const std::string& response);
std::string ssh_key_fingerprint(const std::string& keyscan_line);
ServiceInspection inspect_connected_service(int fd, const std::string& ip, unsigned port);

} // namespace platform::lan
