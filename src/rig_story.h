// The Story chapter and the current objective at the top of the RIG and of the start menu, next to the pause button.
#pragma once

namespace sbin { class Database; }

namespace rig_story {

// Only the loaded layout copy is changed. `screen_width` is in layout units (the screen is 320 of them high).
bool patch_layout(sbin::Database& db, float screen_width);
bool install();
void layout_added();  // enable updates only after a successful in-memory patch

}  // namespace rig_story
