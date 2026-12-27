// SPDX-License-Identifier: AGPL-3.0-only
#include "rid_broadcast_screen.h"
#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"
#include "map_packs.h"
#include "RemoteIdModel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

namespace screen {
namespace {
using Tool = viewmodel::BaseViewModel::RidBcastTool;
constexpr std::size_t kToolCount = static_cast<std::size_t>(Tool::Count);

struct Pixel { double x, y; };
Pixel map_pixel(int32_t lat_e7, int32_t lon_e7, unsigned zoom) {
    const double world = 256.0 * (1u << zoom);
    const double latitude = std::clamp(static_cast<double>(lat_e7) / 1e7, -85.05112878, 85.05112878) * 3.141592653589793 / 180.0;
    const double longitude = static_cast<double>(lon_e7) / 1e7;
    return {world * (longitude + 180.0) / 360.0,
            world * (1.0 - std::asinh(std::tan(latitude)) / 3.141592653589793) / 2.0};
}
Pixel fleet_point(int32_t lat_e7, int32_t lon_e7, const Pixel& center, unsigned zoom) {
    const auto point = map_pixel(lat_e7, lon_e7, zoom);
    const double world = 256.0 * (1u << zoom);
    double dx = point.x - center.x;
    if (dx > world / 2) dx -= world;
    if (dx < -world / 2) dx += world;
    return {point.x + dx - center.x + 52.0, point.y - center.y + 52.0};
}
}  // namespace

RidBroadcastScreen::RidBroadcastScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) { init(); }

RidBroadcastScreen::~RidBroadcastScreen() {
    if (timer_) lv_timer_delete(timer_);
    // Any navigation destroys this screen; the fake fleet never outlives it.
    view_model().rid_bcast_stop_tx();
}

void RidBroadcastScreen::build_content(lv_obj_t* content) {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto label = [&](lv_obj_t* parent, int x, int y, int width, int size) {
        auto* obj = lv_label_create(parent);
        lv_obj_set_pos(obj, x, y);
        lv_obj_set_width(obj, width);
        auto* font = assets().load_standard_font(size);
        lv_obj_set_style_text_font(obj, font ? font : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(obj, colors.text, 0);
        lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
        return obj;
    };
    title_ = label(content, 8, 1, 175, 14);
    count_ = label(content, 185, 3, 127, 10);
    lv_obj_set_style_text_align(count_, LV_TEXT_ALIGN_RIGHT, 0);
    map_ = lv_obj_create(content);
    lv_obj_remove_style_all(map_);
    lv_obj_set_pos(map_, 5, 18);
    lv_obj_set_size(map_, 104, 104);
    lv_obj_clear_flag(map_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(map_, colors.surface, 0);
    lv_obj_set_style_bg_opa(map_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(map_, 1, 0);
    lv_obj_set_style_border_color(map_, colors.border, 0);
    lv_obj_set_style_radius(map_, 4, 0);
    for (auto& tile : tiles_) {
        tile = lv_image_create(map_);
        lv_obj_add_flag(tile, LV_OBJ_FLAG_HIDDEN);
    }
    for (std::size_t index = 0; index < rings_.size(); ++index) {
        const int diameter = index ? 82 : 42;
        auto* ring = lv_obj_create(map_);
        rings_[index] = ring;
        lv_obj_remove_style_all(ring);
        lv_obj_set_size(ring, diameter, diameter);
        lv_obj_set_pos(ring, (104 - diameter) / 2, (104 - diameter) / 2);
        lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(ring, 1, 0);
        lv_obj_set_style_border_color(ring, colors.border, 0);
        lv_obj_clear_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
    }
    auto* north = label(map_, 48, 2, 12, 9);
    lv_label_set_text(north, "N");
    you_ = lv_obj_create(map_);
    lv_obj_remove_style_all(you_);
    lv_obj_set_size(you_, 6, 6);
    lv_obj_set_pos(you_, 49, 49);
    lv_obj_set_style_radius(you_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(you_, colors.success, 0);
    lv_obj_set_style_bg_opa(you_, LV_OPA_COVER, 0);
    range_ = label(map_, 4, 88, 92, 10);
    credit_ = label(map_, 24, 94, 77, 7);
    lv_label_set_text(credit_, "© OSM contributors");
    lv_obj_add_flag(credit_, LV_OBJ_FLAG_HIDDEN);
    hint_ = label(map_, 9, 37, 88, 10);
    lv_label_set_long_mode(hint_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(hint_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(hint_, colors.warning, 0);
    // Fake aircraft dots plus the operator/orbit-center squares under them.
    for (std::size_t i = 0; i < markers_.size(); ++i) {
        auto* center = centers_[i] = lv_obj_create(map_);
        lv_obj_remove_style_all(center);
        lv_obj_set_size(center, 4, 4);
        lv_obj_set_style_bg_color(center, lv_color_hex(0xD1A8BE), 0);
        lv_obj_set_style_bg_opa(center, LV_OPA_COVER, 0);
        lv_obj_add_flag(center, LV_OBJ_FLAG_HIDDEN);
        auto* marker = markers_[i] = lv_obj_create(map_);
        lv_obj_remove_style_all(marker);
        lv_obj_set_size(marker, 5, 5);
        lv_obj_set_style_radius(marker, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(marker, LV_OPA_COVER, 0);
        lv_obj_add_flag(marker, LV_OBJ_FLAG_HIDDEN);
    }
    // Placement crosshair (warning colour, like the joystick port).
    for (lv_obj_t** line : {&cross_x_, &cross_y_}) {
        *line = lv_line_create(map_);
        lv_obj_set_pos(*line, 0, 0);
        lv_obj_set_style_line_color(*line, colors.warning, 0);
        lv_obj_set_style_line_width(*line, 1, 0);
        lv_obj_add_flag(*line, LV_OBJ_FLAG_HIDDEN);
    }
    cross_dot_ = lv_obj_create(map_);
    lv_obj_remove_style_all(cross_dot_);
    lv_obj_set_size(cross_dot_, 3, 3);
    lv_obj_set_style_bg_color(cross_dot_, colors.warning, 0);
    lv_obj_set_style_bg_opa(cross_dot_, LV_OPA_COVER, 0);
    lv_obj_add_flag(cross_dot_, LV_OBJ_FLAG_HIDDEN);
    for (auto& row : rows_) {
        row.box = lv_obj_create(content);
        lv_obj_remove_style_all(row.box);
        lv_obj_set_pos(row.box, 114, 18);
        lv_obj_set_size(row.box, 201, 24);
        lv_obj_set_style_radius(row.box, 4, 0);
        lv_obj_set_style_bg_opa(row.box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row.box, 1, 0);
        lv_obj_clear_flag(row.box, LV_OBJ_FLAG_SCROLLABLE);
        row.name = label(row.box, 5, 1, 188, 12);
        row.meta = label(row.box, 5, 13, 188, 9);
    }
    message_ = label(content, 8, 126, 304, 10);
    reactive::observe_obj(content, view_model().rid_bcast_subject(), [](lv_observer_t* observer, lv_subject_t*) {
        static_cast<RidBroadcastScreen*>(lv_observer_get_user_data(observer))->render();
    }, this);
    // Live TX counters and orbit motion need a tick the command subjects
    // cannot provide (same pattern as the activity screen).
    timer_ = lv_timer_create([](lv_timer_t* tick) {
        static_cast<RidBroadcastScreen*>(lv_timer_get_user_data(tick))->render();
    }, 500, this);
}

void RidBroadcastScreen::render() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    const bool placing = vm.rid_bcast_placing();
    const auto fleet = vm.rid_bcast_fleet_count();
    const auto zoom = vm.rid_bcast_zoom_level();
    lv_label_set_text(title_, placing ? "Place drone" : "RID broadcast");
    std::string status;
    if (vm.rid_bcast_active()) {
        status = std::to_string(fleet) + " drone" + (fleet == 1 ? "" : "s") +
            (vm.rid_bcast_paused() ? "  TX PAUSED" : "  TX 1Hz") +
            "  " + std::to_string(vm.rid_bcast_frames_sent()) + " sent";
        if (vm.rid_bcast_frames_dropped()) status += "  " + std::to_string(vm.rid_bcast_frames_dropped()) + " drop";
    } else {
        status = fleet ? std::to_string(fleet) + " drone" + (fleet == 1 ? "" : "s") + "  TX OFF" : "No fleet";
    }
    lv_label_set_text(count_, status.c_str());
    lv_obj_set_style_text_color(count_, vm.rid_bcast_active() && !vm.rid_bcast_paused() ? colors.success : colors.text_disabled, 0);

    int32_t origin_lat{}, origin_lon{};
    const bool have_gps = vm.rid_bcast_position(origin_lat, origin_lon);
    const auto center = have_gps ? map_pixel(origin_lat, origin_lon, zoom) : Pixel{};
    const auto center_tile = platform::maps::tile(vm.map_pack(), zoom,
        static_cast<unsigned>(center.x / 256), static_cast<unsigned>(center.y / 256));
    const bool pack_ready = platform::maps::installed(vm.map_pack());
    const bool have_tiles = have_gps && !vm.censor_enabled() && pack_ready &&
        !center_tile.empty() && std::filesystem::is_regular_file(center_tile);
    const char* map_hint = vm.censor_enabled() ?
        (have_gps ? "CENSOR ON\nMAP HIDDEN" : "CENSOR ON\nMAP HIDDEN\nGPS NEEDED") :
        !have_gps ? "GPS FIX\nNEEDED" :
        !pack_ready ? "NO MAP PACK\nINSTALLED" :
        !have_tiles ? "NO TILE AT\nTHIS LOCATION" : "";
    lv_label_set_text(hint_, map_hint);
    if (have_tiles) lv_obj_remove_flag(credit_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(credit_, LV_OBJ_FLAG_HIDDEN);
    for (auto* ring : rings_) {
        if (have_tiles) lv_obj_add_flag(ring, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(ring, LV_OBJ_FLAG_HIDDEN);
    }
    for (std::size_t i = 0; i < tiles_.size(); ++i) {
        const int tx = static_cast<int>(std::floor((center.x - 52) / 256)) + static_cast<int>(i % 2);
        const int ty = static_cast<int>(std::floor((center.y - 52) / 256)) + static_cast<int>(i / 2);
        const auto path = have_tiles && tx >= 0 && ty >= 0 ?
            platform::maps::tile(vm.map_pack(), zoom, static_cast<unsigned>(tx), static_cast<unsigned>(ty)) : std::filesystem::path{};
        if (path.empty() || !std::filesystem::is_regular_file(path)) {
            lv_obj_add_flag(tiles_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const auto source = "A:" + path.string();
        if (source != tile_paths_[i]) {
            tile_paths_[i] = source;
            lv_image_set_src(tiles_[i], tile_paths_[i].c_str());
        }
        lv_obj_set_pos(tiles_[i], static_cast<int>(std::lround(tx * 256 - center.x + 52)),
                                static_cast<int>(std::lround(ty * 256 - center.y + 52)));
        lv_obj_remove_flag(tiles_[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (have_tiles) {
        const auto scale = "z" + std::to_string(zoom);
        lv_label_set_text(range_, scale.c_str());
    } else if (have_gps) {
        // Vector fallback: label the half-span so the cursor distance is honest.
        const double latitude = static_cast<double>(origin_lat) / 1e7 * 3.141592653589793 / 180.0;
        const double meters_per_pixel = 40075017.0 * std::max(0.05, std::cos(latitude)) / (256.0 * (1u << zoom));
        char scale[18];
        remoteIdFormatGridRadius(static_cast<float>(52.0 * meters_per_pixel), scale, sizeof(scale));
        lv_label_set_text(range_, scale);
    } else lv_label_set_text(range_, "");

    // Fake fleet: aircraft dots at live orbit positions, magenta squares at
    // the operator/orbit centers.
    const uint32_t now_ms = vm.rid_bcast_clock_ms();
    for (std::size_t slot = 0; slot < markers_.size(); ++slot) {
        const auto* drone = vm.rid_bcast_drone(slot);
        if (!have_gps || !drone) {
            lv_obj_add_flag(markers_[slot], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(centers_[slot], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const auto telemetry = platform::ridtx::compute_telemetry(*drone, now_ms);
        if (have_tiles) {
            const auto craft = fleet_point(telemetry.latitude_e7, telemetry.longitude_e7, center, zoom);
            lv_obj_set_pos(markers_[slot], std::clamp(static_cast<int>(std::lround(craft.x)) - 2, -4, 103),
                                            std::clamp(static_cast<int>(std::lround(craft.y)) - 2, -4, 103));
            const auto home = fleet_point(drone->center_lat_e7, drone->center_lon_e7, center, zoom);
            lv_obj_set_pos(centers_[slot], std::clamp(static_cast<int>(std::lround(home.x)) - 2, -4, 103),
                                                  std::clamp(static_cast<int>(std::lround(home.y)) - 2, -4, 103));
        } else {
            // Vector fallback around the live GPS fix at the labeled span.
            const double latitude = static_cast<double>(origin_lat) / 1e7 * 3.141592653589793 / 180.0;
            const double meters_per_pixel = 40075017.0 * std::max(0.05, std::cos(latitude)) / (256.0 * (1u << zoom));
            const double craft_east = (static_cast<double>(telemetry.longitude_e7) - origin_lon) / 1e7 * 111320.0 * std::cos(latitude);
            const double craft_north = (static_cast<double>(telemetry.latitude_e7) - origin_lat) / 1e7 * 110540.0;
            lv_obj_set_pos(markers_[slot], std::clamp(static_cast<int>(std::lround(52 + craft_east / meters_per_pixel)) - 2, -4, 103),
                                            std::clamp(static_cast<int>(std::lround(52 - craft_north / meters_per_pixel)) - 2, -4, 103));
            const double home_east = (static_cast<double>(drone->center_lon_e7) - origin_lon) / 1e7 * 111320.0 * std::cos(latitude);
            const double home_north = (static_cast<double>(drone->center_lat_e7) - origin_lat) / 1e7 * 110540.0;
            lv_obj_set_pos(centers_[slot], std::clamp(static_cast<int>(std::lround(52 + home_east / meters_per_pixel)) - 2, -4, 103),
                                                  std::clamp(static_cast<int>(std::lround(52 - home_north / meters_per_pixel)) - 2, -4, 103));
        }
        lv_obj_set_style_bg_color(markers_[slot], colors.info, 0);
        lv_obj_remove_flag(markers_[slot], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(centers_[slot], LV_OBJ_FLAG_HIDDEN);
    }

    // Crosshair only exists in place mode.
    const int cx = vm.rid_bcast_cursor_px();
    const int cy = vm.rid_bcast_cursor_py();
    if (placing && have_gps) {
        cross_h_pts_ = {lv_point_precise_t{static_cast<lv_value_precise_t>(cx - 8), static_cast<lv_value_precise_t>(cy)},
                        lv_point_precise_t{static_cast<lv_value_precise_t>(cx + 8), static_cast<lv_value_precise_t>(cy)}};
        cross_v_pts_ = {lv_point_precise_t{static_cast<lv_value_precise_t>(cx), static_cast<lv_value_precise_t>(cy - 8)},
                        lv_point_precise_t{static_cast<lv_value_precise_t>(cx), static_cast<lv_value_precise_t>(cy + 8)}};
        lv_line_set_points(cross_x_, cross_h_pts_.data(), 2);
        lv_line_set_points(cross_y_, cross_v_pts_.data(), 2);
        lv_obj_remove_flag(cross_x_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(cross_y_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(cross_dot_, cx - 1, cy - 1);
        lv_obj_remove_flag(cross_dot_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(cross_x_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(cross_y_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(cross_dot_, LV_OBJ_FLAG_HIDDEN);
    }

    // Toolbar rows.
    const auto cursor = vm.rid_bcast_tool_cursor();
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        lv_obj_set_pos(row.box, 114, 18 + static_cast<int>(i) * 22);
        lv_obj_set_size(row.box, 201, 20);
        lv_obj_set_width(row.name, 188);
        lv_obj_set_width(row.meta, 188);
        lv_obj_set_y(row.name, 1);
        lv_obj_set_y(row.meta, 11);
        const bool selected = i == cursor && !placing;
        lv_obj_set_style_bg_color(row.box, selected ? colors.button : colors.surface, 0);
        lv_obj_set_style_border_color(row.box, selected ? colors.warning : colors.border, 0);
        const char* name = "";
        const char* meta = "";
        switch (static_cast<Tool>(i)) {
            case Tool::PlaceAtCursor: name = "Place @ crosshair"; meta = "Move in, F/X/Z/C aim, Enter drops"; break;
            case Tool::AddFiveAtGps: name = "Add 5 at GPS"; meta = "Random fleet at your fix"; break;
            case Tool::DeleteLast: name = "Delete last"; meta = "Remove newest drone"; break;
            case Tool::ToggleTx:
                name = vm.rid_bcast_paused() ? "TX paused - resume" :
                       vm.rid_bcast_active() ? "TX active - pause" : "TX off - start";
                meta = "Beacon power toggle";
                break;
            case Tool::ClearFleet: name = "Clear fleet"; meta = "Stop TX and remove all"; break;
            case Tool::Count: break;
        }
        lv_label_set_text(row.name, name);
        lv_label_set_text(row.meta, meta);
        lv_obj_set_style_text_color(row.name, colors.text, 0);
        lv_obj_set_style_text_color(row.meta, colors.text_disabled, 0);
    }
    lv_label_set_text(message_, vm.rid_bcast_message().c_str());
    lv_obj_set_style_text_color(message_, colors.text_disabled, 0);
    set_key_guide(placing ? "F/X/Z/C Move  Enter Place  Esc Tools"
                          : "F/X Tools  Enter Run  Z/D Zoom  Esc Exit");
}

}  // namespace screen
