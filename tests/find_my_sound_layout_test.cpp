// SPDX-License-Identifier: AGPL-3.0-only
#include "find_my_sound_layout.h"
#include "layout_metrics.h"
#include <cassert>

int main() {
    using namespace view::find_my_sound_layout;
    assert(kViewport.width == 320 && kViewport.height == 124);
    assert(view::kScreenWidth == 320 && view::kScreenHeight == 170);
    assert(view::kTitleBarHeight + kViewport.height + view::kGuideHeight ==
           view::kScreenHeight);
    assert(kIdentity.x == 8 && kIdentity.y == 2 &&
           kIdentity.width == 218 && kIdentity.height == 20);
    assert(kOverallBadge.x == 232 && kOverallBadge.y == 4 &&
           kOverallBadge.width == 80 && kOverallBadge.height == 20);
    assert(kStageRows[0].y == 36 && kStageRows[1].y == 59 && kStageRows[2].y == 82);
    assert(kStageRows[0].width == 304 && kStageRows[0].height == 20);
    assert(kStatus.x == 8 && kStatus.y == 105 &&
           kStatus.width == 304 && kStatus.height == 16);
    assert(kStatus.bottom() <= kViewport.bottom());
    for (const auto row : kStageRows) {
        assert(contains(kViewport, row));
        assert(contains({0, 0, row.width, row.height}, kStageNode));
        assert(contains({0, 0, row.width, row.height}, kStageLabel));
        assert(contains({0, 0, row.width, row.height}, kStageState));
    }
}
