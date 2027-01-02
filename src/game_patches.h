// Port-specific changes to the game itself: its menu data, texts and code.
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

void play_page_sound();  // the menus' page-turn swipe
std::string current_level();  // ID of the level loaded last, e.g. "02_mines_02"
bool loading_wait();     // the loading screen that waits for a tap is up
bool main_menu_quit_added();  // bottom-bar artwork was installed in the loaded layouts

// Debug: load this level (map id, e.g. 01_gov_02) when gameplay starts.
void set_level_override(const std::string& id);
// Forgets that level if the game does not have it, and returns its id ("" if all is well).
std::string drop_unknown_level_override();
bool level_exists(const std::string& id);

}  // namespace patches
