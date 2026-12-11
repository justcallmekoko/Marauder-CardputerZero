// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>

namespace view::find_my_sound_layout {

struct Rect {
    int x, y, width, height;
    constexpr int right() const noexcept { return x + width; }
    constexpr int bottom() const noexcept { return y + height; }
};

constexpr Rect kViewport{0, 0, 320, 124};
constexpr Rect kIdentity{8, 2, 218, 20};
constexpr Rect kTargetMeta{8, 22, 218, 11};
constexpr Rect kOverallBadge{232, 4, 80, 20};
constexpr std::array<Rect, 3> kStageRows{{
    {8, 36, 304, 20},
    {8, 59, 304, 20},
    {8, 82, 304, 20},
}};
constexpr Rect kStageNode{6, 3, 14, 14};
constexpr Rect kStageLabel{28, 3, 150, 14};
constexpr Rect kStageState{182, 3, 114, 14};
constexpr Rect kStatus{8, 105, 304, 16};

constexpr bool contains(Rect outer, Rect inner) noexcept {
    return inner.x >= outer.x && inner.y >= outer.y &&
        inner.right() <= outer.right() && inner.bottom() <= outer.bottom();
}

static_assert(contains(kViewport, kIdentity));
static_assert(contains(kViewport, kTargetMeta));
static_assert(contains(kViewport, kOverallBadge));
static_assert(contains(kViewport, kStageRows[0]));
static_assert(contains(kViewport, kStageRows[1]));
static_assert(contains(kViewport, kStageRows[2]));
static_assert(contains(kViewport, kStatus));
static_assert(contains({0, 0, kStageRows[0].width, kStageRows[0].height}, kStageNode));
static_assert(contains({0, 0, kStageRows[0].width, kStageRows[0].height}, kStageLabel));
static_assert(contains({0, 0, kStageRows[0].width, kStageRows[0].height}, kStageState));

} // namespace view::find_my_sound_layout
