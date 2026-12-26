// Keeps hold of a Kinesis object while the player turns. The game drops it as soon as it could not be picked up anew.
#pragma once

namespace kinesis_hold {
// Called after library loading and before any guest execution. Any other library is left unchanged.
bool install();
}  // namespace kinesis_hold
