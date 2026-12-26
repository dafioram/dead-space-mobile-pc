// The map in the companion window.
#pragma once

#include "companion_pages.h"

namespace companion {

namespace colors {
inline constexpr Color kBackground{4, 11, 16}, kPanel{11, 30, 41}, kEmpty{20, 50, 64}, kLine{44, 102, 127}, kDim{104, 158, 180},
    kText{169, 228, 251}, kBright{238, 250, 255}, kBlue{53, 200, 245}, kAmber{255, 184, 77}, kRed{255, 91, 71},
    kInk{4, 20, 28};
}

// Fills the window. `area` (in drawing coordinates) is the part that is not covered by anything else, and
// `marker` the size of symbols.
struct MapArea {
    float x = 0, y = 0, w = 0, h = 0;
};
void draw_map(Canvas& canvas, const State& state, const MapOptions& options, const MapArea& area, float marker);

// What the enemies' symbols mean, one below the other, in Survival. Those that are not there now are dimmed.
void draw_legend(Canvas& canvas, const MapState& map, float x, float y, float size, float row);

}  // namespace companion
