// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "theme.h"

namespace view::widgets {

struct SelectionCheckbox {
    lv_obj_t* frame{};
    lv_obj_t* check{};
};

inline SelectionCheckbox create_selection_checkbox(lv_obj_t* parent, int x, int y) {
    SelectionCheckbox result;
    result.frame = lv_obj_create(parent);
    lv_obj_remove_style_all(result.frame);
    lv_obj_set_pos(result.frame, x, y);
    lv_obj_set_size(result.frame, 14, 14);
    lv_obj_set_style_radius(result.frame, 3, 0);
    lv_obj_set_style_border_width(result.frame, 1, 0);
    lv_obj_set_style_bg_opa(result.frame, LV_OPA_COVER, 0);
    lv_obj_clear_flag(result.frame, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(result.frame, LV_OBJ_FLAG_CLICKABLE);

    result.check = lv_line_create(result.frame);
    static constexpr lv_point_precise_t points[] = {{2, 7}, {5, 10}, {11, 3}};
    lv_line_set_points(result.check, points, 3);
    lv_obj_set_pos(result.check, 0, 0);
    lv_obj_set_size(result.check, 14, 14);
    lv_obj_set_style_line_width(result.check, 2, 0);
    lv_obj_set_style_line_rounded(result.check, true, 0);
    lv_obj_add_flag(result.check, LV_OBJ_FLAG_HIDDEN);
    return result;
}

inline void set_selection_checkbox(const SelectionCheckbox& item, bool visible, bool checked,
                                   bool enabled, const ThemePalette& colors, lv_color_t accent) {
    if (!visible) { lv_obj_add_flag(item.frame, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(item.frame, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(item.frame, colors.surface, 0);
    lv_obj_set_style_border_color(item.frame,
        !enabled ? colors.text_disabled : checked ? accent : colors.border, 0);
    lv_obj_set_style_line_color(item.check, enabled ? accent : colors.text_disabled, 0);
    if (checked) lv_obj_remove_flag(item.check, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(item.check, LV_OBJ_FLAG_HIDDEN);
}

} // namespace view::widgets
