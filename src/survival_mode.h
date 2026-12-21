// iPad Survival Mode runtime integration:
// - Bridges staged <game-dir>/ios_assets/ survival maps & level_index.sb into Android's engine.
// - Drives DSSurvivalComponent escalating waves via native GameObjectSpawnZone instances.
// - Tracks kills, combos, score, personal bests (in port_settings.ini), protects campaign saves,
//   and renders the Survival HUD and F4 Arena Picker overlay.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "memory.h"

union SDL_Event;

namespace survival {

// Scans <ios_assets_dir>/published/ for the 4 iPad Survival arenas and level_index.sb.
void init(const std::string& ios_assets_dir);

// Installs guest hooks (Necromorph kill counting and player death detection).
void install();

// True if at least one iPad Survival arena + level_index.sb were found in ios_assets.
bool available();
int available_arena_count();
bool arena_available(int number_1_to_4);

// True while currently in a Survival arena (or transitioning into one).
bool is_active();

// True while campaign level/checkpoint saves (*_LevelSave.sb / *_CheckpointSave.sb) must be suppressed.
bool suppress_campaign_saves();

// Asset bridge called by patches::asset() and AssetManager.list("published/maps").
std::shared_ptr<const std::vector<u8>> asset(const std::string& normalized_path);
void append_map_listings(std::vector<std::string>& filenames);

// Called by patches::on_load_level whenever Application::loadLevel runs.
void on_level_load(const std::string& level_id);

// Startup request from CLI (--survival 1..4): overrides the first level loaded.
void set_startup_arena(int number_1_to_4);
int startup_arena();

// Launches Survival arena 1..4 immediately (safe from console or picker).
bool launch_arena(int number_1_to_4, bool timed = false);

// Called on the game thread every gameplay frame (from input::frame / NativeOnDrawFrame).
void game_frame(u32 world, u32 player);

// Handles F4 arena picker and Survival Game Over Retry/Menu hotkeys.
bool event(const SDL_Event& e);
bool click(float gx, float gy);
bool picker_open();
// True while gameplay is frozen behind the 5 Minutes to Kill completion results screen.
bool results_freeze_active();

// Draws Survival HUD, wave banner, Game Over summary, or F4 Arena Picker overlay.
void draw(int screen_w, int screen_h);

// Console summary text for /survival.
std::string status_summary();

}  // namespace survival
