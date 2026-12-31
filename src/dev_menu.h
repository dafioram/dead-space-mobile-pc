// The game's own developer menu and its model, texture and particle viewer. Both are complete in the retail library, and
// the menu is built at every start, but nothing in the retail game shows them. Main thread, between two frames.
#pragma once
#include <SDL.h>

namespace dev_menu {

void install();  // hooks (call once after the library is loaded)
bool is_open();
bool set_open(bool open);  // false: not available
bool start_viewer();       // leaves what is running; false: not available
bool viewer_open();
// While the menu or the viewer is open. True: the event is used up. Mouse events are not; they go to the game as touches.
bool event(const SDL_Event& e);

}  // namespace dev_menu
