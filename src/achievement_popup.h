// The "Achievement unlocked" box at the top of the screen. The original draws it pixel for pixel, 258 pixels wide on every
// screen, so on a PC monitor it was tiny beside the rest of the HUD. Now it grows with the screen height as the HUD does.
#pragma once

namespace achievement_popup {
// The part of a picture's width in its texture (0 to 1), without half a texel at both ends. An enlarged picture fades out
// there, and the box is two halves side by side, so there was a dark line between them.
struct Span {
    float from, to;
};
inline Span without_soft_ends(Span u, int texels) {
    if (texels < 2) return u;
    const float half = (u.to - u.from) * 0.5f / float(texels);
    return {u.from + half, u.to - half};
}

// Called after library loading and before any guest execution. False if the game's code is not as expected.
bool install();
}  // namespace achievement_popup
