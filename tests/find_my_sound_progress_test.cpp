// SPDX-License-Identifier: AGPL-3.0-only
#include "find_my_sound_progress.h"
#include <cassert>

int main() {
    using model::FindMySoundStage;
    using model::advance_find_my_sound_stage;

    auto stage = FindMySoundStage::Connect;
    stage = advance_find_my_sound_stage(stage, "Connecting to Find My device");
    assert(stage == FindMySoundStage::Connect);
    stage = advance_find_my_sound_stage(stage, "Discovering sound service");
    assert(stage == FindMySoundStage::Service);
    stage = advance_find_my_sound_stage(stage, "Writing FMNA sound command");
    assert(stage == FindMySoundStage::Command);
    assert(advance_find_my_sound_stage(stage, "Discovering sound service") ==
           FindMySoundStage::Command);

    stage = FindMySoundStage::Connect;
    stage = advance_find_my_sound_stage(stage, "Discovering AirTag sound service");
    assert(stage == FindMySoundStage::Service);
    assert(advance_find_my_sound_stage(stage, "Discovering AirTag sound characteristic") ==
           FindMySoundStage::Service);
    assert(advance_find_my_sound_stage(stage, "Submitting AirTag sound command") ==
           FindMySoundStage::Command);
    assert(advance_find_my_sound_stage(FindMySoundStage::Connect,
                                       "Find My sound helper unavailable") ==
           FindMySoundStage::Connect);
}
