// The companion window's pages.
#pragma once

#include <vector>

#include "companion_canvas.h"
#include "companion_policy.h"
#include "companion_state.h"

namespace companion {

enum class Page { map, stats };

struct Box {
    float x = 0, y = 0, w = 0, h = 0;  // window pixels
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

enum class Action { show_map, show_stats, zoom_in, zoom_out, turn_map, show_enemies };
struct Button {
    Box box;
    Action action;
};

struct MapOptions {
    bool turning = true;         // the way the player faces is up
    bool story_enemies = false;  // always shown in Survival
    int story_zoom = kDefaultStoryZoom, survival_zoom = kDefaultSurvivalZoom;  // into kZoomScales
    int room_zoom = 0;  // Zero-G rooms seen from the side; not saved
    int& zoom(const State& state) { return state.map.room ? room_zoom : state.survival.active ? survival_zoom : story_zoom; }
    int zoom(const State& state) const { return const_cast<MapOptions*>(this)->zoom(state); }
    bool turns(const State& state) const { return turning && !state.map.room && zoom(state) > 0; }
};

// Changes the zoom of the page that is shown; false if there is nothing further in that direction.
bool zoom_map(MapOptions& options, const State& state, int step, bool small);

// Draws everything and returns what can be clicked.
std::vector<Button> draw_page(Canvas& canvas, const State& state, Page page, const MapOptions& options, bool small);

}  // namespace companion
