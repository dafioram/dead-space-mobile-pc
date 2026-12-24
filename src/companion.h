// Optional second window with read-only game information (issue 112). Main thread only.
#pragma once

#include <string>
#include <vector>

#include "companion_policy.h"

union SDL_Event;
struct SDL_Window;

namespace companion {

// `run_only` comes from the command line: used instead of the saved setting, and not saved.
void init(SDL_Window* game, void* gl_context, const std::string& assets_dir, std::optional<Choice> run_only);
void shutdown();

// Call first for every event. True: it was not meant for the game.
bool event(const SDL_Event& e);
// Once per displayed frame, after the game's buffer swap.
void frame();

Choice choice();
void set_choice(const Choice& choice);  // from Options: saved, and applied at the next frame()
bool has_focus();
// The RIG button: from the map to the stats or back. False if the player cannot see the companion.
bool switch_page();

// The last drawn picture as RGB (dev command "companion shot"). False if the window is not open.
bool read_pixels(std::vector<unsigned char>& rgb, int& w, int& h);

}  // namespace companion
