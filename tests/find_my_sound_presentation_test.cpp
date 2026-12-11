// SPDX-License-Identifier: AGPL-3.0-only
#include "find_my_sound_presentation.h"
#include <cassert>
#include <string_view>

int main() {
    using model::FindMySoundStage;
    using namespace view::find_my_sound;
    const auto review = present(Lifecycle::Review, FindMySoundStage::Connect);
    assert(std::string_view(review.badge) == "CONFIRM");
    assert((review.stages == std::array{StageState::Ready, StageState::Waiting, StageState::Waiting}));

    const auto connecting = present(Lifecycle::Starting, FindMySoundStage::Connect);
    assert((connecting.stages == std::array{StageState::Working, StageState::Waiting, StageState::Waiting}));
    const auto service = present(Lifecycle::Starting, FindMySoundStage::Service);
    assert((service.stages == std::array{StageState::Done, StageState::Working, StageState::Waiting}));
    const auto command = present(Lifecycle::Starting, FindMySoundStage::Command);
    assert((command.stages == std::array{StageState::Done, StageState::Done, StageState::Working}));

    const auto finished = present(Lifecycle::Finished, FindMySoundStage::Command);
    assert(std::string_view(finished.badge) == "DONE");
    assert((finished.stages == std::array{StageState::Done, StageState::Done, StageState::Done}));
    const auto uncertain = present(Lifecycle::Uncertain, FindMySoundStage::Command);
    assert(std::string_view(uncertain.badge) == "UNCERTAIN");
    assert((uncertain.stages == std::array{StageState::Done, StageState::Done, StageState::Uncertain}));
    const auto cleanup = present(Lifecycle::Cleanup, FindMySoundStage::Command);
    assert(std::string_view(cleanup.badge) == "CLEANUP");
    assert((cleanup.stages == std::array{StageState::Done, StageState::Done, StageState::Done}));

    for (const auto stage : {FindMySoundStage::Connect, FindMySoundStage::Service,
                             FindMySoundStage::Command}) {
        const auto error = present(Lifecycle::Error, stage);
        const auto failed = model::find_my_sound_stage_index(stage);
        for (std::size_t index = 0; index < error.stages.size(); ++index)
            assert(error.stages[index] == (index < failed ? StageState::Done :
                   index == failed ? StageState::Failed : StageState::Waiting));
    }
    assert(std::string_view(label(StageState::Uncertain)) == "UNCERTAIN");
}
