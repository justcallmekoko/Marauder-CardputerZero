// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "raw_hci_advertising.h"

namespace viewmodel {

enum class BluetoothAttackState { Review, Armed, Starting, Running, Stopping, Finished, Error };

inline BluetoothAttackState raw_hci_event_state(
    BluetoothAttackState current, platform::RawHciPollKind event) noexcept {
    using Event = platform::RawHciPollKind;
    switch (event) {
        case Event::Acquiring:
            return current == BluetoothAttackState::Stopping ? current : BluetoothAttackState::Starting;
        case Event::Ready:
        case Event::Progress:
            // Progress may already be buffered when the user requests stop. It
            // describes past transmission and must never undo the stopping latch.
            return current == BluetoothAttackState::Stopping ? current : BluetoothAttackState::Running;
        case Event::Restoring:
        case Event::ExpectedStop:
        case Event::Completed:
        case Event::Failure:
            return BluetoothAttackState::Stopping;
        case Event::None:
            return current;
    }
    return current;
}

inline BluetoothAttackState raw_hci_finished_state(bool restored, bool failed) noexcept {
    return restored && !failed ? BluetoothAttackState::Finished : BluetoothAttackState::Error;
}

} // namespace viewmodel
