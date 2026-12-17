// SPDX-License-Identifier: AGPL-3.0-only
#include "expansion_usb.h"

#include <utility>

#if defined(__linux__) && !USE_DESKTOP
#include <fcntl.h>
#include <unistd.h>
#endif

namespace platform {
namespace {

int read_pin(const std::string& path) {
#if defined(__linux__) && !USE_DESKTOP
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    char text[8]{};
    const auto count = read(fd, text, sizeof(text));
    close(fd);
    if (count <= 0) return -1;
    unsigned value = 0;
    bool digit = false;
    for (ssize_t index = 0; index < count; ++index) {
        const char ch = text[index];
        if (ch == '\n' || ch == '\r') break;
        if (ch < '0' || ch > '9') return -1;
        digit = true;
        value = value * 10 + static_cast<unsigned>(ch - '0');
        if (value > 255) return -1;
    }
    return digit ? (value ? 1 : 0) : -1;
#else
    (void)path;
    return -1;
#endif
}

bool write_pin(const std::string& path, int value) {
#if defined(__linux__) && !USE_DESKTOP
    if (value != 0 && value != 1) return false;
    if (read_pin(path) == value) return true;
    const int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    const char text = value ? '1' : '0';
    const bool written = write(fd, &text, 1) == 1;
    const bool closed = close(fd) == 0;
    if (!written || !closed) return false;
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
        if (read_pin(path) == value) return true;
        if (attempt < 4) usleep(20'000);
    }
    return false;
#else
    (void)path;
    (void)value;
    return false;
#endif
}

} // namespace

ExpansionUsbSession::ExpansionUsbSession(std::string switch_path, std::string power_path)
    : switch_path_(std::move(switch_path)), power_path_(std::move(power_path)) {
    original_switch_ = read_pin(switch_path_);
    original_power_ = read_pin(power_path_);
    available_ = original_switch_ >= 0 && original_power_ >= 0;
    if (!available_) error_ = "Expansion USB controls unavailable";
}

ExpansionUsbSession::~ExpansionUsbSession() { (void)restore(); }

bool ExpansionUsbSession::usb_enabled() const {
    return available_ && read_pin(switch_path_) == 1;
}

bool ExpansionUsbSession::set_pair(int switch_state, int power_state) {
    // Route away from USB before removing power; supply power before routing to USB.
    if (switch_state == 0 && !write_pin(switch_path_, 0)) return false;
    if (!write_pin(power_path_, power_state)) return false;
    if (switch_state == 1 && !write_pin(switch_path_, 1)) return false;
    return read_pin(switch_path_) == switch_state && read_pin(power_path_) == power_state;
}

bool ExpansionUsbSession::apply(bool usb_enabled) {
    if (!available_) return false;
    const int before_switch = read_pin(switch_path_);
    const int before_power = read_pin(power_path_);
    if (before_switch < 0 || before_power < 0) {
        error_ = "Expansion USB state unavailable";
        return false;
    }
    // The UART GPS helper may also use EXT 5 V. GPIO mode only changes the
    // mux; keep power available until all app helpers have stopped on exit.
    const bool applied = usb_enabled ?
        write_pin(power_path_, 1) && write_pin(switch_path_, 1) :
        write_pin(switch_path_, 0);
    if (!applied || read_pin(switch_path_) != (usb_enabled ? 1 : 0) ||
        (usb_enabled && read_pin(power_path_) != 1)) {
        error_ = set_pair(before_switch, before_power) ?
            "Could not switch expansion USB pins" :
            "Expansion USB state changed; exit to restore";
        return false;
    }
    changed_ = true;
    error_.clear();
    return true;
}

bool ExpansionUsbSession::restore() {
    if (!available_ || !changed_) return true;
    if (!set_pair(original_switch_, original_power_)) {
        error_ = "Could not restore expansion pin state";
        return false;
    }
    changed_ = false;
    error_.clear();
    return true;
}

} // namespace platform
