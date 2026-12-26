// The companion window's page: the map, with what the player needs in the corners.
#pragma once

#include "companion_canvas.h"
#include "companion_policy.h"
#include "companion_state.h"

namespace companion {

struct MapOptions {
    bool turning = false;        // the way the player faces is up
    bool story_enemies = false;  // always shown in Survival
    int story_zoom = kDefaultStoryZoom, survival_zoom = kDefaultSurvivalZoom;  // into kZoomScales
    int room_zoom = 0;  // Zero-G rooms seen from the side; not saved
    // The level to go back to from the whole one.
    int story_close = kDefaultStoryZoom, survival_close = kDefaultStoryZoom, room_close = kDefaultStoryZoom;
    int& zoom(const State& state) { return state.map.room ? room_zoom : state.survival.active ? survival_zoom : story_zoom; }
    int& close_zoom(const State& state) { return state.map.room ? room_close : state.survival.active ? survival_close : story_close; }
    int zoom(const State& state) const { return const_cast<MapOptions*>(this)->zoom(state); }
    bool turns(const State& state) const { return turning && !state.map.room && zoom(state) > 0; }
};

// False if there is nothing further in that direction.
bool zoom_map(MapOptions& options, const State& state, int step, const Page& page);
// Between the whole level and the last zoom level that was closer. False if there is no map or nothing closer.
bool toggle_whole_level(MapOptions& options, const State& state, const Page& page);

void draw_page(Canvas& canvas, const State& state, const MapOptions& options, const Page& page);

}  // namespace companion
