// The hologram over an item (name, picture, amount) is a panel in the scene that may not look taller than a number of pixels.
// That number was chosen for the phones of 2011: on a high resolution the panel became tiny. Here it grows with the screen,
// and so does the picture the panel is drawn into, which would be blurred otherwise.
#pragma once

#include <algorithm>

namespace pickup_label {

inline constexpr float kPhoneLimit = 200.0f;  // pixels, in the game: Tweaks +0xd80
inline constexpr float kFrom = 720.0f;        // the screen height it fits; on lower ones it stays the game's
inline constexpr float limit(int screen_h) { return std::max(kPhoneLimit, kPhoneLimit * float(screen_h) / kFrom); }

// Width and height of the picture. The game's 256 is about as large as the panel looks from 2 m away at 1080p.
inline constexpr int texture_size(int screen_h) {
    int size = 256;
    while (size < 1024 && size * 1080 < 256 * screen_h) size *= 2;
    return size;
}

// Called after library loading and before any guest execution. Any other library is left unchanged.
bool install(int screen_h);
}  // namespace pickup_label
