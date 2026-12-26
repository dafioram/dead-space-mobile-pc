// Port-specific additions to the game itself: an "Anti-Aliasing" row in the Options menu.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "memory.h"

namespace patches {

// Asset overrides: returns patched file contents for the given asset path, or null.
std::shared_ptr<const std::vector<u8>> asset(const std::string& path);
void append_asset_list(const std::string& dir, std::vector<std::string>& names);

// Installs code hooks into the loaded game library.
void install();

// Called once per frame on the render thread.
void frame();

// Options menu paging (main thread): turns the open options window one page (dir -1 / +1).
// False if no options window is open or it is already at that end.
bool options_page(int dir);
bool options_open();     // an options window is on screen
bool options_row_is_action(u32 button);  // that left arrow's row waits for a key or resets: no value to change
void set_pause_options_arrow(int side, u32 button);  // the pause menu's side arrow (0 left, 1 right) was created
void play_page_sound();  // the menus' page-turn swipe
bool options_turning();  // the open options window is mid-page-slide animation
std::string current_level();  // ID of the level loaded last, e.g. "02_mines_02"
bool loading_wait();     // the loading screen that waits for a tap is up
bool options_wheel(int dy);  // scrolls a category page by rows (mouse wheel, keyboard); false if it did not move
// A tap at game screen pixels: true (consumed) if it hit the page arrows in the options header.
bool options_click(float x, float y);
bool main_menu_quit_added();  // bottom-bar artwork was installed in the loaded layouts

// Debug: load this level (map id, e.g. 01_gov_02) when gameplay starts.
void set_level_override(const std::string& id);
// Forgets that level if the game does not have it, and returns its id ("" if all is well).
std::string drop_unknown_level_override();
bool level_exists(const std::string& id);

}  // namespace patches
