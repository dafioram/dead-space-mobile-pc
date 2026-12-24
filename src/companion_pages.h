// The companion window's pages.
#pragma once

#include "companion_canvas.h"
#include "companion_policy.h"
#include "companion_state.h"

namespace companion {

enum class Page { map, stats };

struct MapOptions {
    bool turning = false;        // the way the player faces is up
    bool story_enemies = false;  // always shown in Survival
    int story_zoom = kDefaultStoryZoom, survival_zoom = kDefaultSurvivalZoom;  // into kZoomScales
    int room_zoom = 0;  // Zero-G rooms seen from the side; not saved
    int& zoom(const State& state) { return state.map.room ? room_zoom : state.survival.active ? survival_zoom : story_zoom; }
    int zoom(const State& state) const { return const_cast<MapOptions*>(this)->zoom(state); }
    bool turns(const State& state) const { return turning && !state.map.room && zoom(state) > 0; }
};

// Changes the zoom of the page that is shown; false if there is nothing further in that direction.
bool zoom_map(MapOptions& options, const State& state, int step, bool small);

void draw_page(Canvas& canvas, const State& state, Page page, const MapOptions& options, bool small);

}  // namespace companion
