// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "find_my_sound_progress.h"
#include <array>
#include <cstddef>

namespace view::find_my_sound {

enum class Lifecycle { Review, Starting, Finished, Uncertain, Cleanup, Error };
enum class StageState { Ready, Working, Done, Uncertain, Failed, Waiting };
enum class Tone { Warning, Info, Success, Error };

struct Presentation {
    const char* badge;
    Tone tone;
    std::array<StageState, 3> stages;
};

constexpr Presentation present(Lifecycle lifecycle, model::FindMySoundStage stage) noexcept {
    Presentation result{"FAILED", Tone::Error,
                        {StageState::Waiting, StageState::Waiting, StageState::Waiting}};
    const auto current = static_cast<std::size_t>(model::find_my_sound_stage_index(stage));
    if (lifecycle == Lifecycle::Review) {
        result.badge = "CONFIRM";
        result.tone = Tone::Warning;
        result.stages[0] = StageState::Ready;
        return result;
    }
    if (lifecycle == Lifecycle::Finished || lifecycle == Lifecycle::Cleanup) {
        result.badge = lifecycle == Lifecycle::Finished ? "DONE" : "CLEANUP";
        result.tone = lifecycle == Lifecycle::Finished ? Tone::Success : Tone::Warning;
        result.stages = {StageState::Done, StageState::Done, StageState::Done};
        return result;
    }
    if (lifecycle == Lifecycle::Uncertain) {
        result.badge = "UNCERTAIN";
        result.tone = Tone::Warning;
        result.stages = {StageState::Done, StageState::Done, StageState::Uncertain};
        return result;
    }
    result.badge = lifecycle == Lifecycle::Starting ? "WORKING" : "FAILED";
    result.tone = lifecycle == Lifecycle::Starting ? Tone::Info : Tone::Error;
    for (std::size_t index = 0; index < result.stages.size(); ++index) {
        if (index < current) result.stages[index] = StageState::Done;
        else if (index == current) result.stages[index] =
            lifecycle == Lifecycle::Starting ? StageState::Working : StageState::Failed;
    }
    return result;
}

constexpr const char* label(StageState state) noexcept {
    switch (state) {
    case StageState::Ready: return "READY";
    case StageState::Working: return "WORKING";
    case StageState::Done: return "DONE";
    case StageState::Uncertain: return "UNCERTAIN";
    case StageState::Failed: return "FAILED";
    case StageState::Waiting: return "WAITING";
    }
    return "WAITING";
}

} // namespace view::find_my_sound
