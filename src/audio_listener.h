// Where the game's own sound code finds the camera it hears through. The world layer is there all
// the time, but while the console changes the level it has no world, and so no camera.
#pragma once

#include "memory.h"

namespace audio_listener {

// `world_layer` is what Application::getWorldLayer() returned. 0 when there is no camera. The
// position is at +0x08 and the point it looks at is at +0x18, three floats each.
inline u32 camera(u32 world_layer) {
    u32 at = world_layer;
    for (const u32 offset : {0x00u, 0x58u, 0x28u}) {
        if (!at || !mem::range_mapped(at + offset, 4)) return 0;
        at = mem::r32(at + offset);
    }
    return at && mem::range_mapped(at, 0x24) ? at : 0;
}

}  // namespace audio_listener
