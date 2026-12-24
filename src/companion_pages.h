// The companion window's pages.
#pragma once

#include <array>

#include "companion_canvas.h"
#include "companion_policy.h"
#include "companion_state.h"

namespace companion {

enum class Page { map, stats };
inline constexpr std::array<Page, 2> kPages = {Page::map, Page::stats};

struct Box {
    float x = 0, y = 0, w = 0, h = 0;  // window pixels
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// Draws everything and returns where the tabs are, in the order of kPages.
std::array<Box, kPages.size()> draw_page(Canvas& canvas, const State& state, Page page, bool small);

}  // namespace companion
