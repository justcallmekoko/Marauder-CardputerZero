// SPDX-License-Identifier: AGPL-3.0-only
#include "raw_hci_attack_state.h"

#include <iostream>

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
    using State = viewmodel::BluetoothAttackState;
    using Event = platform::RawHciPollKind;

    CHECK(viewmodel::raw_hci_event_state(State::Starting, Event::Ready) == State::Running);
    CHECK(viewmodel::raw_hci_event_state(State::Running, Event::Progress) == State::Running);

    // Once stop is requested, buffered pre-stop activity cannot resume the UI.
    CHECK(viewmodel::raw_hci_event_state(State::Stopping, Event::Acquiring) == State::Stopping);
    CHECK(viewmodel::raw_hci_event_state(State::Stopping, Event::Ready) == State::Stopping);
    CHECK(viewmodel::raw_hci_event_state(State::Stopping, Event::Progress) == State::Stopping);

    // Reaching the conservative parent bound is an expected stop. A subsequent
    // verified restoration is successful, not a synthetic helper failure.
    CHECK(viewmodel::raw_hci_event_state(State::Running, Event::ExpectedStop) == State::Stopping);
    CHECK(viewmodel::raw_hci_event_state(State::Stopping, Event::Completed) == State::Stopping);
    CHECK(viewmodel::raw_hci_finished_state(true, false) == State::Finished);
    CHECK(viewmodel::raw_hci_finished_state(true, true) == State::Error);
    CHECK(viewmodel::raw_hci_finished_state(false, false) == State::Error);

    return failures == 0 ? 0 : 1;
}
