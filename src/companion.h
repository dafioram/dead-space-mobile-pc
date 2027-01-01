// Optional second window with read-only game information (issue 112). Main thread only.
#pragma once

#include <string>
#include <vector>

#include "companion_policy.h"

union SDL_Event;
struct SDL_Window;

namespace companion {

// `choice` comes from the command line. Off: there is no window.
void init(SDL_Window* game, void* gl_context, const std::string& assets_dir, const Choice& choice);
void shutdown();

// Call first for every event. True: it was not meant for the game.
bool event(const SDL_Event& e);
// Once per displayed frame, after the game's buffer swap.
void frame();

void set_choice(const Choice& choice);  // applied at the next frame()
bool is_open();
void show_story_enemies(bool on);  // on the Story map, at once; the setting itself is companion_enemies
bool has_focus();
// The RIG button: the map close up or the whole level. False if the player cannot see the companion, or it has no map.
bool switch_zoom();

// The last drawn picture as RGB (dev command "companion shot"). False if the window is not open.
bool read_pixels(std::vector<unsigned char>& rgb, int& w, int& h);

}  // namespace companion
