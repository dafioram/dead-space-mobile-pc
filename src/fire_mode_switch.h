// How a gun changes between its two fire modes (Alt Fire).
//
// - Ripper: a press during the switch turns it back from where it is, as with the Plasma Cutter. The Line Gun and the Corer go
//   back at once too. The Ripper is the only gun with a state of its own for the switch and followed a press only when idle, so for
//   0.4 seconds it ignored it. This is so in the original game. Now its animation runs backwards from there, and forwards again
//   with the next press. (The animation the other way does not fit: its arm is not in the same place at any given time.)
// - Ripper and Line Gun: they do not fire during the switch. A shot skipped the rest of it and came from the new mode at once. The
//   Plasma Cutter does fire, as it can at any angle, and the Corer has no animation for its switch.
#pragma once

namespace fire_mode_switch {
// Called after library loading and before any guest execution. False if the game's code is not as expected.
bool install();
}  // namespace fire_mode_switch
