// iPad Survival Mode & Chapter Select runtime integration:
// - Bridges staged <game-dir>/ios_assets/ survival maps, level_index.sb, ui_frontend.m3g, and
//   checkpoints.m3g into Android's engine.
// - Drives native retail UI_PLAY, UI_SURVIVAL_SELECT_ENDLESS, UI_SURVIVAL_SELECT_TIMED,
//   UI_CHAPTER_SELECT, and UI_SURVIVAL_RESULTS_* screens with real thumbnails and stats.
// - Drives DSSurvivalComponent escalating waves via native GameObjectSpawnZone instances,
//   tracks kills/dismemberments/combos/score/personal bests (in port_settings.ini), and protects
//   campaign saves.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "companion_state.h"
#include "memory.h"

union SDL_Event;

namespace survival {

// Scans <ios_assets_dir>/published/ for the 4 iPad Survival arenas and level_index.sb.
void init(const std::string& ios_assets_dir);

// Installs guest hooks (UI screens, Necromorph kills, limb dismemberments, and player death).
void install();

// True if at least one iPad Survival arena + level_index.sb were found in ios_assets.
bool available();
int available_arena_count();
// True when the iPad ui_frontend.m3g (Play/Select/Results artwork) replaces Android's.
bool ipad_menu_art_available();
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

// Startup request from CLI (--survival 1..4): launches that arena as soon as the title screen is up.
void set_startup_arena(int number_1_to_4);
int startup_arena();
// Leaves the title screen the same way, for a new Story game in the slot that is selected (--map).
void set_startup_new_game();

// Launches Survival arena 1..4 immediately (safe from console or menu).
bool launch_arena(int number_1_to_4, bool timed = false);

// Called on the game thread every gameplay frame (from input::frame / NativeOnDrawFrame).
void game_frame(u32 world, u32 player);

// Handles Escape -> Back on native Play / Survival Select / Chapter Select menu screens.
bool event(const SDL_Event& e);

// Survival Select / Chapter Select (main thread): whether one is on screen, whether it has a page that way
// (dir -1 / +1), and a request to turn it. `step_back` keeps the last card selected when stepping backwards.
bool select_screen_open();
// The main menu's "Hard unlocked" / "New Game+ unlocked" notice is up. The game takes only a touch there.
bool unlock_notice_open();
bool select_can_page(int dir);
bool select_page(int dir, bool step_back = false);

// True while gameplay is frozen behind the native Survival Results screen.
bool results_freeze_active();

// Draws in-game Survival HUD bar, wave banner, and the Story toast for banked rewards.
void draw(int screen_w, int screen_h);

// The run in progress, for the companion window. Not active outside Survival.
companion::SurvivalState companion_state();

// Console summary text for /survival.
std::string status_summary();

}  // namespace survival
