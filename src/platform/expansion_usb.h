// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <string>

namespace platform {

// Owns the Cardputer Zero EXT USB/GPIO mux and its 5 V output for one app run.
// The saved preference is held by the model; this object only owns live state.
class ExpansionUsbSession {
public:
    ExpansionUsbSession(
        std::string switch_path = "/sys/class/leds/ext_usb_gpio_fun/brightness",
        std::string power_path = "/sys/class/leds/ext_5v_out/brightness");
    ~ExpansionUsbSession();

    ExpansionUsbSession(const ExpansionUsbSession&) = delete;
    ExpansionUsbSession& operator=(const ExpansionUsbSession&) = delete;

    bool available() const { return available_; }
    bool usb_enabled() const;
    const std::string& error() const { return error_; }
    bool apply(bool usb_enabled);
    bool restore();

private:
    bool set_pair(int switch_state, int power_state);
    std::string switch_path_, power_path_, error_;
    int original_switch_{-1}, original_power_{-1};
    bool available_{};
    bool changed_{};
};

} // namespace platform
