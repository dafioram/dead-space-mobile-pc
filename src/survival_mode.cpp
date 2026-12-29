#include "survival_mode.h"

#include <SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <random>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "config.h"
#include "cpu.h"
#include "custom_map.h"
#include "devmode.h"
#include "difficulty.h"
#include "elf_loader.h"
#include "game_patches.h"
#include "guest_util.h"
#include "hle/gles.h"
#include "host_file.h"
#include "input.h"
#include "log.h"
#include "memory.h"
#include "menu_nav.h"
#include "objects.h"
#include "settings.h"
#include "survival_hud.h"
#include "survival_mode_core.h"
#include "survival_save.h"
#include "survival_sounds.h"

namespace survival {

namespace {

namespace fs = std::filesystem;

// Native guest GameMode::GameModeType enum (verified from GameMode*::getMode()).
enum class GameModeType : u32 {
    Map = 0,       // Story / standard map
    Tram = 1,      // Tram sequence
    Boss = 2,      // Boss arena
    Survival = 3,  // iPad Survival Mode
};

// Native GameObjectSpawnZone::State values representing an idle/reusable zone.
enum class SpawnZoneState : u32 {
    Idle = 0,
    Finished = 4,
};

// Native LayerMainMenu::State values (verified in LayerMainMenu::stateToTag).
enum class MainMenuState : u32 {
    Reveal = 0x01u,  // what a new menu starts with: the camera flies in, then MainMenu
    HardUnlocked = 0x05u,         // notices shown once after finishing the game
    NewGamePlusUnlocked = 0x06u,
    MainMenu = 0x07u,
    Profile = 0x08u,
    Difficulty = 0x0au,
    PlayModeSelect = 0x0bu,         // UI_PLAY
    SurvivalSelectTimed = 0x0cu,    // UI_SURVIVAL_SELECT_TIMED
    SurvivalSelectEndless = 0x0du,  // UI_SURVIVAL_SELECT_ENDLESS
    ChapterSelect = 0x0eu,          // UI_CHAPTER_SELECT
    ContinueCompleted = 0x10u,
    ContinueStory = 0x11u,
};

// Native SmallButton::IconType values (verified in SmallButton::C1 / SmallButton::setIcon).
enum class SmallButtonIcon : u32 {
    Close = 0u,
    Ok = 1u,
    Home = 2u,
    Back = 3u,
    Reset = 4u,
};

enum class PlayModeChoice : int {
    Story = 0,
    Chapter = 1,
    Endless = 2,
    Timed = 3,
};

// Native SaveGame::SaveType values (verified in SaveGame::getSaveType / GameWorld::initObjects).
enum class SaveType : u32 {
    None = 0u,
    Level = 1u,       // Carry over player gear/stats; start level fresh at starting spawn
    Checkpoint = 2u,  // Restore checkpoint transform, actors, objectives, and triggers
};

// Native LayerGameWorld::State values (verified in LayerGameWorld::stateTransition / onFadeOutFinished).
enum class GameWorldState : u32 {
    FadeIn = 1u,
    Playing = 2u,
    EndScreenFadeIn = 3u,
    DeadScreen = 4u,
    SurvivalResults = 6u,
    QuitToMainMenu = 7u,
    EndLevel = 8u,
    RestartCheckpoint = 9u,
    RestartLevel = 10u,
    StartCredits = 11u,
    SurvivalHome = 12u,
    SurvivalLevels = 13u,
};

// Native Item::Type values relevant to Survival.
enum class ItemType : u32 {
    PlasmaCutterAmmo = 7u,
    PowerNode = 14u,
};

// Native guest object field offsets (verified against libDeadSpace.so).
constexpr u32 kMinValidGuestPtr = 0x10000u;
constexpr u32 kGameObjectTypeOffset = 0x28u;
constexpr u32 kGameObjectAgeMsOffset = 0x38u;
constexpr u32 kGameObjectWorldOffset = 0x10u;
constexpr u32 kGameWorldPlayerOffset = 0xd4u;
constexpr u32 kPlayerGrappleEnemyOffset = 0x384u;
constexpr u32 kPlayerGrappleWonState = 7u;
constexpr u32 kExplosiveLastHitIdOffset = 0x238u;
constexpr u32 kHitEventSourceOffset = 0x00u;
constexpr u32 kHitEventZoneOffset = 0x0cu;
constexpr u32 kHitEventSegmentOffset = 0x10u;
constexpr u32 kHitEventDamageTypeOffset = 0x54u;
constexpr u32 kHitEventIdOffset = 0x6cu;
constexpr u32 kHitEventSize = 0x70u;
constexpr u32 kGameObjectActorDataOffset = 0x2cu;
constexpr u32 kGameObjectFlagsOffset = 0x48u;
constexpr u32 kGameObjectTransformOffset = 0x58u;
constexpr u32 kTransformOriginOffset = 0x34u;
constexpr u32 kNecromorphBehaviourOffset = 0x184u;
constexpr u32 kGameObjectVtblGetPosSlot = 0xc4u;
constexpr u32 kGameObjectVtblIsAliveSlot = 0x110u;
constexpr u32 kGameObjectVtblGetPathConnTypeSlot = 0x120u;
constexpr u32 kPathNodeNameOffset = 0x04u;
constexpr u32 kPathNodeConnsListOffset = 0x1cu;
constexpr u32 kPathNodePosOffset = 0x28u;
constexpr u32 kPathNodeUpOffset = 0x38u;
constexpr u32 kPathNodeMinReadSize = 0x44u;
constexpr u32 kPathNodeTypeWall = 2u;  // PathNode::TYPE at +0; walls and ceilings
constexpr u32 kPathConnTypeOffset = 0x0cu;
constexpr u32 kPathListNodeValueOffset = 0x08u;
constexpr u32 kPathListNodeMinReadSize = 0x0cu;
constexpr u32 kAiCanSeeNodeMask = 0x17u;
constexpr u32 kAiCanSeeSweptMask = 0x9fu;
constexpr u32 kSlasherResumeChaseCanAttackOff1 = 0x1a0u;  // 0x15a3c4 - 0x15a224 (out-of-range chase check)
constexpr u32 kSlasherResumeChaseCanAttackOff2 = 0x308u;  // 0x15a52c - 0x15a224 (post-idle/strafe chase check)
constexpr u32 kFollowPathAiCanSee2RetOff = 0x1a0u;        // 0x11f930 - 0x11f790 (lookahead corner-cut check)
constexpr u32 kChargeUpdateEndOff = 0x19cu;               // 0x14a5a4 - 0x14a408 (after setImmovable(1) in stasis)
constexpr u32 kWanderAiCanSeeSweptRetOff1 = 0x4cu;        // 0x1501f0 - 0x1501a4 (1s periodic LOS check)
constexpr u32 kWanderAiCanSeeSweptRetOff2 = 0xbcu;        // 0x150260 - 0x1501a4 (waypoint arrival LOS check)
constexpr float kPathNodeMinUpDot = 0.85f;
constexpr float kPathFallbackMaxDistSq = 25.0f * 25.0f;
constexpr float kDirectGroundCheckMinHoriz = 1.25f;
constexpr float kDirectGroundProbeSpacing = 1.0f;
constexpr int kDirectGroundMaxProbes = 16;
constexpr u32 kVerboseAiDiagIntervalMs = 5000u;
constexpr float kPathSameNodeNearStartSq = 4.0f;
constexpr float kPathSameNodeMinGoalSq = 9.0f;
constexpr std::size_t kMaxPathNodesScan = 2048u;
constexpr std::size_t kMaxPathConnsPerNode = 64u;
constexpr std::size_t kMaxPathVisChecks = 12u;
constexpr std::size_t kMaxPathCandidates = 4u;
constexpr u32 kActorDataNameBeginOffset = 0x0cu;
constexpr u32 kActorDataNameEndOffset = 0x10u;
constexpr u32 kActorDataMinReadSize = 0x14u;
constexpr u32 kActorNameMaxBytes = 512u;
constexpr u32 kSpawnZoneStateOffset = 0x174u;
constexpr u32 kSpawnZoneReusableOffset = 0x188u;
constexpr u32 kSpawnZoneCurrentEnemyOffset = 0x18cu;
constexpr u32 kSpawnZoneSurvivalFlagOffset = 0x1e0u;
constexpr u32 kPlayerHealthOffset = 0x25cu;
constexpr u32 kPlayerHealthFilterOffset = 0x260u;
constexpr u32 kPlayerWeaponsBaseOffset = 0x2d4u;
constexpr u32 kPlayerPlasmaCutterOffset = 0x2d4u;
constexpr u32 kPlayerStasisSlotOffset = 0x2e4u;     // last weapon slot; the saw is not a weapon object
constexpr u32 kPlayerCurrentWeaponOffset = 0x2e8u;
constexpr u32 kPlayerStasisOffset = 0x308u;         // the same Stasis weapon again
constexpr u32 kPlayerPlasmaSawFlagOffset = 0x52du;  // read by canSlash()
constexpr u32 kPlayerInventoryOffset = 0x530u;
constexpr u32 kPlayerKinesisFlagOffset = 0x5d4u;    // read by canTelekinesis()
constexpr u32 kInventoryNodesOffset = 0x14u;
constexpr u32 kInventoryCreditsOffset = 0x18u;
constexpr u32 kWeaponOwnedOffset = 0x174u;
constexpr u32 kWeaponVtblSetClipSlot = 0x1bcu;
constexpr u32 kWeaponVtblGetClipSizeSlot = 0x1c4u;
constexpr u32 kWeaponIndexPlasmaCutter = 0u;
constexpr u32 kMaxWeaponIndex = 4u;
constexpr u32 kItemStructSize = 0x10u;
constexpr u32 kItemTypeOffset = 0x4u;
constexpr u32 kItemCountOffset = 0x8u;
constexpr u32 kMaxInventoryAmount = 999999999u;  // Credits, Power Nodes
constexpr int kStoryToastMs = 4000;
constexpr u32 kTweaksMinUpdateRangeOffset = 0x374u;
constexpr u32 kTweaksMaxEnemiesOffset = 0x1068u;
constexpr u32 kTweaksMaxWithBruteOffset = 0x106cu;
constexpr u32 kTweaksMaxItemsOffset = 0x1084u;  // on the ground; only read in Survival (GameObjectPickup::doSpawnArc)
constexpr u32 kPlayerSinceHitOffset = 0x2d0u;   // milliseconds
constexpr float kSurvivalUpdateRangeMeters = 120.0f;
constexpr u32 kGameWorldPathFinderOffset = 0x360u;
constexpr int kStartupLaunchFrames = 30;
constexpr u32 kMainMenuStateOffset = 0x4cu;
constexpr u32 kMainMenuStateTimeOffset = 0x50u;
constexpr u32 kMainMenuLayoutOffset = 0x160u;
constexpr u32 kMainMenuSelectedProfileOffset = 0x1bcu;
constexpr u32 kMainMenuCameraAnimOffset = 0x1c0u;
constexpr u32 kMainMenuCheckpointsPackOffset = 0x1c4u;
constexpr u32 kSaveGameCheatGameOffset = 0xe0u;
constexpr u32 kSaveGameChapterReplayOffset = 0xe2u;
constexpr u32 kGameWorldStateOffset = 0x16a0u;
constexpr u32 kGameWorldFogOffset = 0x1754u;
constexpr u32 kGameWorldHudOffset = 0x260u;
constexpr u32 kGameWorldLayerFadeOffset = 0x18u;       // the layer's own fade to or from black (0: none)
constexpr u32 kGameWorldEndScreenOffset = 0x16c0u;     // WidgetHandler of the dead / results page
constexpr u32 kGameWorldEndScreenFadeOffset = 0x1740u; // how far that page has faded in, 0 to 1
constexpr u32 kFogAlphaOffset = 0xa8u;
constexpr u32 kHudStateOffset = 0x298u;
constexpr u32 kPlayerStateOffset = 0x210u;
constexpr u32 kPlayerDeathMethodOffset = 0x254u;  // argument of GameObjectPlayable::die
constexpr u32 kDeathMethodLong = 2u;              // lost grabs and suffocation: the one long animation
constexpr u32 kGameWorldStateTransGetLayoutOff = 0x144u;  // 0x0b42c0 - 0x0b417c
constexpr u32 kGameWorldStateTransBtnNoOff = 0x3c8u;      // 0x0b4544 - 0x0b417c
constexpr u32 kWidgetHandlerTexturePackOffset = 0x68u;
constexpr u32 kWidgetHandlerLayoutOffset = 0x74u;
constexpr u32 kLayoutWidgetSubLayoutOffset = 0x38u;
constexpr u32 kLayoutIdOffset = 0x10u;
constexpr u32 kLayoutAlphaOffset = 0x24u;
constexpr u32 kEntityVisibleOffset = 0x54u;
constexpr u32 kEntityVtblGetRectSlot = 0x30u;
constexpr u32 kSubLayoutLayoutOffset = 0x6cu;
constexpr u32 kStringIdEventNameOffset = 0x08u;
constexpr u32 kGameAllocatorAllocSlot = 0x0cu;
constexpr u32 kLargeButtonSize = 0x164u;
constexpr u32 kStretchButtonSize = 0x104u;
constexpr u32 kSmallButtonSize = 0x164u;
constexpr u32 kArrowButtonSize = 0xd4u;
constexpr u32 kBackgroundFogSize = 0xacu;
constexpr u32 kAllocatorDefaultAlign = 4u;
constexpr u32 kGuestWstringStructSize = 0x18u;
constexpr u32 kSpriteGraphicsAlphaBlend = 0x40u;
constexpr float kChapterLockIconSize = 42.0f;
constexpr u32 kTimedLowClockWarningMs = 30000u;
constexpr const char* kShowStatsKey = "survival_show_stats";
constexpr int kProfileSlotCount = survival_core::kSaveSlots;
constexpr int kNoProfileSelected = -1;

// Survival Mode runtime tuning & bounds.
constexpr int kMinTweaksMaxEnemies = 2;
constexpr int kMaxTweaksMaxEnemies = 16;
constexpr int kMinTweaksMaxWithBrute = 1;
constexpr int kMaxTweaksMaxWithBrute = 12;
constexpr float kDefaultMaxSpawnRange = 99.0f;
constexpr u64 kDeathDedupWindowMs = 5000u;
constexpr u64 kDeathDedupPruneAgeMs = 60000u;
constexpr std::size_t kDeathDedupPruneThreshold = 64u;
constexpr u32 kRngInitialSeed = 0x53555256u;  // "SURV"
constexpr u32 kArenaSeedSalt = 0x9e3779b9u;

std::string g_ios_assets_dir;
std::array<bool, 4> g_arena_present{};
int g_arena_count = 0;
std::string g_ipad_level_index_path;
std::string g_ipad_ui_frontend_path;
std::string g_ipad_ui_ingame_path;
std::string g_ipad_checkpoints_path;
int g_startup_arena = 0;
int g_startup_wait_frames = -1;  // --survival N: frames the title screen must still be up before it launches; -1 = done

std::mutex g_mu;
std::atomic<bool> g_active{false};
std::atomic<bool> g_pending_survival{false};
std::atomic<bool> g_results_freeze{false};
std::atomic<bool> g_chapter_replay_active{false};
std::atomic<bool> g_pending_chapter_replay{false};
int g_unlocked_chapters = 1;
int g_selected_profile_slot = kNoProfileSelected;

int g_active_arena_num = 0;
survival_core::Mode g_next_launch_mode = survival_core::Mode::Endless;
survival_core::Scheduler g_sched;
bool g_zones_bound = false;
bool g_gear_granted = false;
bool g_used_profile_loadout = false;
bool g_gameplay_started = false;
bool g_best_updated = false;
int g_nodes_found = 0;  // Power Nodes picked up in this run
bool g_rewards_banked = false;
int g_reward_slot = kNoProfileSelected;
int g_bests_slot = 0;  // of the current or last run
survival_core::StoryPayout g_story_payout;
survival_core::Rewards g_story_toast_amount;
int g_story_toast_ms = 0;
u32 g_story_toast_last_ticks = 0;
int g_pending_heal_hp = 0;
u32 g_last_ticks = 0;
u32 g_last_ai_diag_ticks = 0;
u32 g_bound_world = 0;
std::vector<u32> g_zone_addrs;  // parallel to g_sched.plan().zones
std::unordered_map<u32, u64> g_counted_deaths;  // obj addr -> elapsed_ms of last counted death
std::unordered_map<u32, int> g_last_hit_ids;  // obj addr -> ID of the last shot or blast that hit it
std::unordered_map<u32, int> g_blast_ids;     // exploding obj addr -> ID of its blast (see on_blast)
int g_next_blast_id = survival_core::kNoHitId - 1;
survival_core::WanderRetryTracker g_wander_retry;
std::mt19937 g_rng{kRngInitialSeed};

int g_pending_launch_arena = 0;  // 1..4 to launch on main thread
survival_core::Mode g_pending_launch_mode = survival_core::Mode::Endless;
std::string g_pending_launch_chapter;
std::string g_pending_chapter_level;
std::string g_active_chapter_level;
u32 g_layer_game_world = 0;
survival_core::ResultsCount g_results_count;  // (this and the next two: game thread only)
u32 g_results_layout = 0;
u32 g_results_last_ticks = 0;
std::atomic<bool> g_results_skip{false};  // a click or key while it counts: show the rest at once
survival_core::RunEndWatch g_run_end;  // (this and the next two: game thread only)
u32 g_run_end_last_ticks = 0;
bool g_run_end_page_forced = false;
bool g_saved_update_range_valid = false;
u32 g_saved_update_range_bits = 0;
std::atomic<bool> g_pending_menu_back{false};

// Native UI_PLAY + retail Select menu state (accessed only on the guest main thread).
u32 g_main_menu = 0;
std::array<u32, 4> g_play_mode_btns{};  // Story, Chapter, Endless, Timed LargeButton*
u32 g_play_info_sublayout = 0;
PlayModeChoice g_play_mode_selected = PlayModeChoice::Story;
bool g_play_menu_needs_init = false;
MainMenuState g_active_select_state = MainMenuState::MainMenu;
int g_select_page = 0;
int g_select_item = 0;
std::array<u32, survival_core::kCardsPerPage> g_select_card_btns{};
std::array<u32, survival_core::kCardsPerPage> g_select_card_entities{};
u32 g_select_arrow_left_btn = 0;
u32 g_select_arrow_left_ent = 0;
u32 g_select_arrow_right_btn = 0;
u32 g_select_arrow_right_ent = 0;
u32 g_select_ok_btn = 0;
bool g_select_needs_init = false;
int g_pending_page_turn = 0;      // -1 / +1 requested by the keyboard or controller
bool g_pending_page_step_back = false;
u32 g_return_to_menu_state = 0;  // Non-zero when BTN_LEVELS on Survival Results returns to Select: the menu opens on it
int g_return_to_arena_idx = 0;
std::atomic<bool> g_on_custom_menu{false};

// Cached guest function addresses resolved in install().
u32 fn_spawnzone_spawn = 0;
u32 vtbl_spawnzone = 0;
u32 fn_world_keep_alive = 0;
u32 fn_world_obj_alive = 0;
u32 fn_player_allow_spawns = 0;
u32 fn_tweaks_get = 0;
u32 fn_player_get_health_max = 0;
u32 fn_player_set_health = 0;
u32 fn_player_get_stasis_max = 0;
u32 fn_player_set_stasis = 0;
u32 fn_player_set_current_weapon = 0;
u32 fn_signal_filter_set_steady = 0;
u32 fn_weapon_set_ammo_display = 0;
u32 fn_item_ctor = 0;
u32 fn_inventory_add_item = 0;
u32 fn_app_inst = 0;
u32 fn_load_level = 0;
u32 fn_get_game_alloc = 0;
u32 fn_entity_get_id = 0;
u32 fn_large_btn_ctor = 0;
u32 fn_stretch_btn_ctor = 0;
u32 fn_stretch_btn_set_text = 0;
u32 fn_small_btn_ctor = 0;
u32 fn_small_btn_set_icon = 0;
u32 fn_arrow_btn_ctor = 0;
u32 fn_bg_fog_ctor = 0;
u32 fn_sp_widget_default_ctor = 0;
u32 fn_sp_widget_from_large = 0;
u32 fn_sp_widget_from_stretch = 0;
u32 fn_sp_widget_from_small = 0;
u32 fn_sp_fog_dtor = 0;
u32 fn_sp_entity_dtor = 0;
u32 fn_sp_teximg_dtor = 0;
u32 fn_text_mgr_inst = 0;
u32 fn_text_mgr_get_cstr = 0;
u32 fn_btn_set_selected = 0;
u32 fn_btn_set_enabled = 0;
u32 fn_btn_get_active_rect = 0;
u32 fn_layout_set_entity_visible = 0;
u32 fn_layout_set_mutable_text = 0;
u32 fn_layout_get_entity = 0;
u32 fn_entity_set_anchor_offset = 0;
u32 fn_texpack_get_image = 0;
u32 fn_sg_push = 0;
u32 fn_sg_pop = 0;
u32 fn_sg_set_blending = 0;
u32 fn_sg_set_color = 0;
u32 fn_sg_draw_image = 0;
u32 fn_menu_state_transition = 0;
u32 fn_menu_set_layout_name = 0;
u32 fn_menu_set_layout_title = 0;
u32 fn_menu_set_camera_anim = 0;
u32 fn_gw_state_transition = 0;
u32 fn_wh_set_alpha = 0;
u32 fn_hud_is_paused = 0;
u32 g_gw_state_trans_get_layout_ret = 0;
u32 g_gw_state_trans_btn_no_ret = 0;
u32 fn_settings_inst = 0;
u32 fn_settings_profile_active = 0;
u32 fn_settings_get_profile = 0;
u32 fn_settings_get_current_profile = 0;
u32 fn_save_get_difficulty = 0;
u32 fn_settings_get_profile_index = 0;
u32 fn_settings_set_profile_index = 0;
u32 fn_save_mark_game_start = 0;
u32 fn_save_has_completed = 0;
u32 fn_save_get_current_level = 0;
u32 fn_save_load_checkpoint = 0;
u32 fn_save_load_level = 0;
u32 fn_wstring_dealloc = 0;
u32 fn_action_get_owner = 0;
u32 fn_action_get_player = 0;
u32 fn_player_is_grappling = 0;
u32 fn_obj_ai_can_see_swept = 0;
u32 fn_obj_ai_can_see_node = 0;
u32 fn_obj_get_up = 0;
u32 fn_world_get_ground_point = 0;
u32 fn_obj_set_immovable = 0;
u32 fn_path_conn_get_type = 0;
u32 fn_world_get_nearest_surface = 0;
u32 fn_pathnode_can_connect = 0;
u32 fn_pathfinder_astar = 0;
u32 fn_behaviour_get_action_name = 0;
u32 g_slasher_chase_can_attack_ret1 = 0;
u32 g_slasher_chase_can_attack_ret2 = 0;
u32 g_follow_path_can_see2_ret = 0;
u32 g_wander_los_ret1 = 0;
u32 g_wander_los_ret2 = 0;
survival_core::CodeRanges g_survival_rules;  // the game's code that has rules of its own for Survival and is told of it
u32 g_brute_intro_animend_begin = 0;
u32 g_brute_intro_animend_end = 0;

std::shared_ptr<const std::vector<u8>> g_patched_level_index;
std::shared_ptr<const std::vector<u8>> g_ipad_ui_frontend;
std::shared_ptr<const std::vector<u8>> g_ipad_ui_ingame;
std::shared_ptr<const std::vector<u8>> g_ipad_checkpoints;
std::unordered_map<std::string, std::shared_ptr<const std::vector<u8>>> g_map_cache;

std::vector<u8> read_host_file(const std::string& path) {
    std::vector<u8> out;
    std::FILE* f = host_file::open(path, "rb");
    if (!f) return out;
    u8 buf[65536];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return out;
}

int get_best(int slot, const char* metric, int arena_num, bool timed) {
    return survival_save::get(slot, survival_core::best_key(metric, arena_num, timed));
}
int get_best_time_sec(int slot, int arena_num) { return get_best(slot, "best_time", arena_num, false) / 1000; }
int get_best_score(int slot, int arena_num, bool timed) { return get_best(slot, "best_score", arena_num, timed); }
int get_best_combo(int slot, int arena_num, bool timed) { return get_best(slot, "best_combo", arena_num, timed); }

void save_personal_bests_locked() {
    if (g_best_updated || g_active_arena_num < 1 || g_active_arena_num > 4) return;
    g_best_updated = true;
    const bool timed = g_sched.is_timed();
    const auto keep_best = [&](const char* metric, int value) {
        if (value <= get_best(g_bests_slot, metric, g_active_arena_num, timed)) return;
        survival_save::set(g_bests_slot, survival_core::best_key(metric, g_active_arena_num, timed), value);
    };
    if (!timed) keep_best("best_time", int(g_sched.elapsed_ms()));
    keep_best("best_kills", g_sched.kills());
    keep_best("best_score", g_sched.score());
    keep_best("best_combo", g_sched.best_combo());
}

// The slot whose best results the menu shows: the one selected in it.
int menu_slot() {
    if (g_main_menu >= kMinValidGuestPtr && mem::range_mapped(g_main_menu + kMainMenuSelectedProfileOffset, 4))
        return survival_core::slot_for_bests(int(mem::r32(g_main_menu + kMainMenuSelectedProfileOffset)));
    return survival_core::slot_for_bests(g_selected_profile_slot);
}

void set_pending_survival_rewards(int slot, const survival_core::Rewards& r) {
    survival_save::set(slot, {{survival_save::kCredits, r.credits}, {survival_save::kNodes, r.nodes}});
}

survival_core::Rewards get_pending_survival_rewards(int slot) {
    return {std::max(0, survival_save::get(slot, survival_save::kCredits)),
            std::max(0, survival_save::get(slot, survival_save::kNodes))};
}

survival_core::Rewards add_pending_survival_rewards(int slot, const survival_core::Rewards& earned) {
    const auto sum = [](int a, int b) {
        return int(std::min<std::int64_t>(survival_save::kMaxWaiting, std::int64_t(a) + std::max(0, b)));
    };
    const survival_core::Rewards cur = get_pending_survival_rewards(slot);
    const survival_core::Rewards next{sum(cur.credits, earned.credits), sum(cur.nodes, earned.nodes)};
    set_pending_survival_rewards(slot, next);
    return next;
}

void bank_survival_rewards_locked() {
    if (g_rewards_banked) return;
    g_rewards_banked = true;
    const survival_core::Rewards earned{g_sched.credits_earned(), g_nodes_found};
    if (earned.empty()) return;
    if (g_reward_slot < 0 || g_reward_slot >= kProfileSlotCount) {
        LOGI("[survival] earned %d credits, %d power nodes (no active save slot selected; not banked)", earned.credits,
             earned.nodes);
        return;
    }
    const survival_core::Rewards total = add_pending_survival_rewards(g_reward_slot, earned);
    LOGI("[survival] banked +%d Survival credits, +%d power nodes to slot %d (pending total=%d, %d)", earned.credits,
         earned.nodes, g_reward_slot, total.credits, total.nodes);
}

void reset_story_reward_state(bool clear_toast = false) {
    g_story_payout.inventory_replaced();
    if (clear_toast) {
        std::lock_guard lk(g_mu);
        g_story_toast_amount = {};
        g_story_toast_ms = 0;
        g_story_toast_last_ticks = 0;
    }
}

std::string read_guest_wstring(u32 ws_addr) {
    if (ws_addr < kMinValidGuestPtr || !mem::range_mapped(ws_addr, 8)) return {};
    const u32 p = mem::r32(ws_addr);
    const u32 e = mem::r32(ws_addr + 4);
    if (p < kMinValidGuestPtr || e <= p || (e - p) > kActorNameMaxBytes || !mem::range_mapped(p, e - p)) return {};
    std::string out;
    out.reserve((e - p) / 2);
    for (u32 q = p; q < e; q += 2) {
        const u16 ch = mem::r16(q);
        if (ch == 0) break;
        out += char(ch & 0xffu);
    }
    return out;
}

u32 alloc_guest_wide_cstr(const char* ascii) {
    static std::unordered_map<std::string, u32> cache;
    const std::string key(ascii);
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    const u32 bytes = u32((key.size() + 1) * 2);
    const u32 addr = mem::data_alloc(bytes, 2);
    for (std::size_t i = 0; i < key.size(); ++i) mem::w16(addr + u32(i * 2), u8(key[i]));
    mem::w16(addr + u32(key.size() * 2), 0);
    cache.emplace(key, addr);
    return addr;
}

u32 alloc_guest_ascii_cstr(const char* ascii) {
    static std::unordered_map<std::string, u32> cache;
    const std::string key(ascii);
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    const u32 bytes = u32(key.size() + 1);
    const u32 addr = mem::data_alloc(bytes, 1);
    for (std::size_t i = 0; i < key.size(); ++i) mem::w8(addr + u32(i), u8(key[i]));
    mem::w8(addr + u32(key.size()), 0);
    cache.emplace(key, addr);
    return addr;
}

// guest::wstring() memory is never freed; use this for a string needed every frame. Only for functions that take
// the string as const&.
u32 cached_guest_wstring(const char* ascii) {
    static std::unordered_map<std::string, u32> cache;
    const auto [it, added] = cache.try_emplace(ascii, 0u);
    if (added) it->second = guest::wstring(it->first);
    return it->second;
}

void set_stretch_button_localized_text(u32 btn, const char* string_id, const char* fallback) {
    if (!fn_stretch_btn_set_text || btn < kMinValidGuestPtr) return;
    if (fn_text_mgr_inst && fn_text_mgr_get_cstr) {
        const u32 tm = cpu::call(fn_text_mgr_inst, {});
        if (tm >= kMinValidGuestPtr) {
            static u32 ws_buf = 0;
            if (!ws_buf) ws_buf = mem::data_alloc(kGuestWstringStructSize, 4);
            for (u32 off = 0; off < kGuestWstringStructSize; off += 4) mem::w32(ws_buf + off, 0);
            cpu::call(fn_text_mgr_get_cstr, {ws_buf, tm, alloc_guest_ascii_cstr(string_id)});
            const bool has_text = !read_guest_wstring(ws_buf).empty();
            if (has_text) {
                cpu::call(fn_stretch_btn_set_text, {btn, ws_buf});
            }
            if (fn_wstring_dealloc) cpu::call(fn_wstring_dealloc, {ws_buf});
            if (has_text) return;
        }
    }
    cpu::call(fn_stretch_btn_set_text, {btn, guest::wstring(fallback)});
}

u32 alloc_game_mem(u32 bytes) {
    if (!fn_get_game_alloc) return 0;
    const u32 alloc = cpu::call(fn_get_game_alloc, {});
    if (alloc < kMinValidGuestPtr || !mem::range_mapped(alloc, 4)) return 0;
    const u32 vt = mem::r32(alloc);
    if (vt < kMinValidGuestPtr || !mem::range_mapped(vt + kGameAllocatorAllocSlot, 4)) return 0;
    const u32 fn_alloc = mem::r32(vt + kGameAllocatorAllocSlot);
    return cpu::call(fn_alloc, {alloc, bytes, 0, 0, kAllocatorDefaultAlign, 0});
}

std::string read_save_current_level(u32 save_ptr) {
    if (save_ptr < kMinValidGuestPtr || !fn_save_get_current_level) return {};
    static u32 ws_buf = 0;
    if (!ws_buf) ws_buf = mem::data_alloc(kGuestWstringStructSize, 4);
    for (u32 off = 0; off < kGuestWstringStructSize; off += 4) mem::w32(ws_buf + off, 0);
    cpu::call(fn_save_get_current_level, {ws_buf, save_ptr});
    std::string level_id = read_guest_wstring(ws_buf);
    if (fn_wstring_dealloc) cpu::call(fn_wstring_dealloc, {ws_buf});
    return level_id;
}

void apply_play_mode_selection() {
    if (fn_btn_set_selected) {
        for (int i = 0; i < 4; ++i) {
            const u32 btn = g_play_mode_btns[std::size_t(i)];
            if (btn >= kMinValidGuestPtr) {
                cpu::call(fn_btn_set_selected, {btn, i == static_cast<int>(g_play_mode_selected) ? 1u : 0u});
            }
        }
    }
    if (fn_layout_set_entity_visible && g_play_info_sublayout >= kMinValidGuestPtr &&
        mem::range_mapped(g_play_info_sublayout + kSubLayoutLayoutOffset, 4)) {
        const u32 info_layout = mem::r32(g_play_info_sublayout + kSubLayoutLayoutOffset);
        if (info_layout >= kMinValidGuestPtr) {
            static constexpr std::array<const char*, 4> kDescNames = {
                "TEXT_STORY", "TEXT_CHAPTER", "TEXT_ENDLESS", "TEXT_TIMED"};
            for (int i = 0; i < 4; ++i) {
                const u32 visible = (i == static_cast<int>(g_play_mode_selected)) ? 1u : 0u;
                cpu::call(fn_layout_set_entity_visible, {info_layout, alloc_guest_wide_cstr(kDescNames[std::size_t(i)]), visible});
            }
        }
    }
}

void trigger_story_for_selected_profile(u32 menu) {
    if (!fn_settings_inst || !fn_settings_profile_active || !fn_menu_state_transition) return;
    if (menu < kMinValidGuestPtr || !mem::range_mapped(menu + kMainMenuSelectedProfileOffset, 4)) return;
    const int slot = int(mem::r32(menu + kMainMenuSelectedProfileOffset));
    const u32 settings = cpu::call(fn_settings_inst, {});
    const bool active = (cpu::call(fn_settings_profile_active, {settings, u32(slot)}) & 0xffu) != 0;
    if (!active) {
        cpu::call(fn_menu_state_transition, {menu, static_cast<u32>(MainMenuState::Difficulty)});
        return;
    }
    bool completed_at_end = false;
    if (fn_settings_get_profile && fn_save_has_completed) {
        const u32 sp_ptr = cpu::call(fn_settings_get_profile, {settings, u32(slot)});
        if (sp_ptr >= kMinValidGuestPtr && mem::range_mapped(sp_ptr, 4)) {
            const u32 save = mem::r32(sp_ptr);
            if (save >= kMinValidGuestPtr && (cpu::call(fn_save_has_completed, {save}) & 0xffu) != 0) {
                if (read_save_current_level(save).empty()) completed_at_end = true;
            }
        }
    }
    cpu::call(fn_menu_state_transition,
              {menu, static_cast<u32>(completed_at_end ? MainMenuState::ContinueCompleted : MainMenuState::ContinueStory)});
}

int query_unlocked_chapters_for_profile(u32 menu) {
    if (!fn_settings_inst || !fn_settings_profile_active || !fn_settings_get_profile) return 0;
    if (menu < kMinValidGuestPtr || !mem::range_mapped(menu + kMainMenuSelectedProfileOffset, 4)) return 0;
    const int slot = int(mem::r32(menu + kMainMenuSelectedProfileOffset));
    const u32 settings = cpu::call(fn_settings_inst, {});
    if ((cpu::call(fn_settings_profile_active, {settings, u32(slot)}) & 0xffu) == 0) {
        return survival_core::unlocked_chapter_count("", false, false);
    }
    const u32 sp_ptr = cpu::call(fn_settings_get_profile, {settings, u32(slot)});
    if (sp_ptr < kMinValidGuestPtr || !mem::range_mapped(sp_ptr, 4)) return 0;
    const u32 save = mem::r32(sp_ptr);
    if (save < kMinValidGuestPtr) return 0;
    const bool completed = fn_save_has_completed && ((cpu::call(fn_save_has_completed, {save}) & 0xffu) != 0);
    return survival_core::unlocked_chapter_count(read_save_current_level(save), completed, true);
}

bool is_select_state(u32 state) {
    return state == static_cast<u32>(MainMenuState::SurvivalSelectEndless) ||
           state == static_cast<u32>(MainMenuState::SurvivalSelectTimed) ||
           state == static_cast<u32>(MainMenuState::ChapterSelect);
}

bool is_custom_menu_state(u32 state) {
    return state == static_cast<u32>(MainMenuState::PlayModeSelect) || is_select_state(state);
}

std::string get_localized_or_fallback(const char* string_id, const char* fallback) {
    if (fn_text_mgr_inst && fn_text_mgr_get_cstr) {
        const u32 tm = cpu::call(fn_text_mgr_inst, {});
        if (tm >= kMinValidGuestPtr) {
            static u32 ws_buf = 0;
            if (!ws_buf) ws_buf = mem::data_alloc(kGuestWstringStructSize, 4);
            for (u32 off = 0; off < kGuestWstringStructSize; off += 4) mem::w32(ws_buf + off, 0);
            cpu::call(fn_text_mgr_get_cstr, {ws_buf, tm, alloc_guest_ascii_cstr(string_id)});
            std::string text = read_guest_wstring(ws_buf);
            if (fn_wstring_dealloc) cpu::call(fn_wstring_dealloc, {ws_buf});
            if (!text.empty()) return text;
        }
    }
    return fallback;
}

u32 get_child_entity(u32 layout, const char* name) {
    if (!fn_layout_get_entity || layout < kMinValidGuestPtr) return 0;
    static u32 sp_buf = 0;
    if (!sp_buf) sp_buf = mem::data_alloc(12, 4);
    mem::w32(sp_buf, 0);
    mem::w32(sp_buf + 4, 0);
    cpu::call(fn_layout_get_entity, {sp_buf, layout, alloc_guest_wide_cstr(name)});
    const u32 ent = mem::r32(sp_buf);
    if (fn_sp_entity_dtor) cpu::call(fn_sp_entity_dtor, {sp_buf});
    return ent;
}

u32 get_sublayout_layout(u32 sublayout_entity) {
    if (sublayout_entity < kMinValidGuestPtr || !mem::range_mapped(sublayout_entity + kSubLayoutLayoutOffset, 4))
        return 0;
    return mem::r32(sublayout_entity + kSubLayoutLayoutOffset);
}

void set_layout_mutable_text(u32 layout, const char* entity_name, const std::string& text) {
    if (!fn_layout_set_mutable_text || layout < kMinValidGuestPtr) return;
    cpu::call(fn_layout_set_mutable_text, {layout, alloc_guest_wide_cstr(entity_name), guest::temp_wstring(text)});
}

void set_layout_entity_vis(u32 layout, const char* entity_name, bool visible) {
    if (!fn_layout_set_entity_visible || layout < kMinValidGuestPtr) return;
    cpu::call(fn_layout_set_entity_visible, {layout, alloc_guest_wide_cstr(entity_name), visible ? 1u : 0u});
}

void set_entity_vis_flag(u32 entity, bool visible) {
    if (entity >= kMinValidGuestPtr && mem::range_mapped(entity + kEntityVisibleOffset, 1)) {
        mem::w8(entity + kEntityVisibleOffset, visible ? 1u : 0u);
    }
}

// ProfileUIAnimator / BorderUIAnimator slides the shared UI_HEADER_MAIN's HEADER_TOP and
// HEADER_BOTTOM off-screen and hides them when leaving UI_PROFILE. Because Android stripped
// custom animators for states 0x0b..0x0e (falling back to DefaultUIAnimator), reset the header
// bars back to zero offset and visible whenever entering UI_PLAY, Survival Select, or Chapter Select.
void ensure_header_main_visible(u32 menu) {
    if (menu < kMinValidGuestPtr || !mem::range_mapped(menu + kMainMenuLayoutOffset, 4)) return;
    const u32 root_lay = mem::r32(menu + kMainMenuLayoutOffset);
    if (root_lay < kMinValidGuestPtr) return;
    const u32 hdr_ent = get_child_entity(root_lay, "HEADER_MAIN");
    if (hdr_ent < kMinValidGuestPtr) return;
    set_entity_vis_flag(hdr_ent, true);
    const u32 hdr_lay = get_sublayout_layout(hdr_ent);
    if (hdr_lay < kMinValidGuestPtr) return;
    for (const char* part : {"HEADER_TOP", "HEADER_BOTTOM"}) {
        const u32 ent = get_child_entity(hdr_lay, part);
        if (ent < kMinValidGuestPtr) continue;
        if (fn_entity_set_anchor_offset) {
            cpu::call(fn_entity_set_anchor_offset, {ent, 0u, 0u});
        }
        set_entity_vis_flag(ent, true);
        if (std::strcmp(part, "HEADER_TOP") == 0) {
            set_layout_entity_vis(get_sublayout_layout(ent), "TEXT_HEADER", true);
        }
    }
}

int select_total_items(MainMenuState st) {
    if (st == MainMenuState::ChapterSelect) return int(survival_core::kChapters.size());
    if (st == MainMenuState::SurvivalSelectEndless || st == MainMenuState::SurvivalSelectTimed) {
        return int(survival_core::kArenas.size());
    }
    return 0;
}

bool select_item_enabled(MainMenuState st, int item_idx) {
    if (item_idx < 0 || item_idx >= select_total_items(st)) return false;
    if (st == MainMenuState::ChapterSelect) return item_idx < g_unlocked_chapters;
    if (st == MainMenuState::SurvivalSelectEndless || st == MainMenuState::SurvivalSelectTimed) {
        return g_arena_present[std::size_t(item_idx)];
    }
    return false;
}

void refresh_select_screen(u32 menu) {
    const MainMenuState st = g_active_select_state;
    const int total = select_total_items(st);
    if (total <= 0) return;

    const int pages = survival_core::select_page_count(total);
    g_select_page = std::clamp(g_select_page, 0, pages - 1);

    ensure_header_main_visible(menu);
    if (fn_menu_set_layout_title && menu >= kMinValidGuestPtr) {
        const std::string title = (st == MainMenuState::ChapterSelect)
                                      ? get_localized_or_fallback("CHAP_TITLE", "//Chapter Select")
                                      : get_localized_or_fallback("SURV_LEVEL", "//Level Select");
        cpu::call(fn_menu_set_layout_title, {menu, guest::wstring(title)});
    }

    const bool is_chapter = (st == MainMenuState::ChapterSelect);
    const bool is_timed = (st == MainMenuState::SurvivalSelectTimed);

    for (int slot = 0; slot < survival_core::kCardsPerPage; ++slot) {
        const u32 btn = g_select_card_btns[std::size_t(slot)];
        const u32 ent = g_select_card_entities[std::size_t(slot)];
        const int item_idx = survival_core::select_item_index(g_select_page, slot);
        const bool has_item = (item_idx >= 0 && item_idx < total);
        set_entity_vis_flag(ent, has_item);
        if (!has_item) {
            if (btn >= kMinValidGuestPtr && fn_btn_set_enabled) cpu::call(fn_btn_set_enabled, {btn, 0u});
            continue;
        }

        const bool enabled = select_item_enabled(st, item_idx);
        const bool selected = enabled && (item_idx == g_select_item);
        if (btn >= kMinValidGuestPtr) {
            if (fn_btn_set_enabled) cpu::call(fn_btn_set_enabled, {btn, enabled ? 1u : 0u});
            if (fn_btn_set_selected) cpu::call(fn_btn_set_selected, {btn, selected ? 1u : 0u});
        }

        const u32 card_lay = get_sublayout_layout(ent);
        if (card_lay < kMinValidGuestPtr) continue;
        for (const char* sub_name : {"BTN_ON", "BTN_OFF"}) {
            const u32 sub_lay = get_sublayout_layout(get_child_entity(card_lay, sub_name));
            if (sub_lay < kMinValidGuestPtr) continue;
            if (is_chapter) {
                const auto& ch = survival_core::kChapters[std::size_t(item_idx)];
                set_layout_mutable_text(sub_lay, "TEXT_DECRIPTION",
                                        std::to_string(ch.number) + ". " + ch.title);
                set_layout_entity_vis(sub_lay, "ICON_LOCK", false);
            } else {
                const auto& a = survival_core::kArenas[std::size_t(item_idx)];
                set_layout_mutable_text(sub_lay, "TEXT_DECRIPTION", a.title);
                set_layout_entity_vis(sub_lay, "ICON", false);
                if (is_timed) {
                    set_layout_entity_vis(sub_lay, "TEXT_HEADER_TIME_BEST", false);
                    set_layout_entity_vis(sub_lay, "TEXT_AMOUNT_TIME", false);
                } else {
                    set_layout_entity_vis(sub_lay, "TEXT_HEADER_TIME_BEST", true);
                    set_layout_entity_vis(sub_lay, "TEXT_AMOUNT_TIME", true);
                    const int bt = get_best_time_sec(menu_slot(), a.number);
                    set_layout_mutable_text(sub_lay, "TEXT_AMOUNT_TIME",
                                            survival_core::format_time(u64(bt) * 1000u));
                }
                set_layout_entity_vis(sub_lay, "TEXT_HEADER_TOTAL_BEST", true);
                set_layout_entity_vis(sub_lay, "TEXT_AMOUNT_TOTAL", true);
                set_layout_mutable_text(sub_lay, "TEXT_AMOUNT_TOTAL",
                                        std::to_string(get_best_score(menu_slot(), a.number, is_timed)));
            }
        }
    }

    const bool show_left = (g_select_page > 0);
    const bool show_right = (g_select_page + 1 < pages);
    if (g_select_arrow_left_ent >= kMinValidGuestPtr) {
        set_layout_entity_vis(get_sublayout_layout(g_select_arrow_left_ent), "BTN_INACTIVE", false);
    }
    set_entity_vis_flag(g_select_arrow_left_ent, show_left);
    if (g_select_arrow_left_btn >= kMinValidGuestPtr && fn_btn_set_enabled) {
        cpu::call(fn_btn_set_enabled, {g_select_arrow_left_btn, show_left ? 1u : 0u});
    }
    if (g_select_arrow_right_ent >= kMinValidGuestPtr) {
        set_layout_entity_vis(get_sublayout_layout(g_select_arrow_right_ent), "BTN_INACTIVE", false);
    }
    set_entity_vis_flag(g_select_arrow_right_ent, show_right);
    if (g_select_arrow_right_btn >= kMinValidGuestPtr && fn_btn_set_enabled) {
        cpu::call(fn_btn_set_enabled, {g_select_arrow_right_btn, show_right ? 1u : 0u});
    }
    if (g_select_ok_btn >= kMinValidGuestPtr && fn_btn_set_enabled) {
        const bool ok_enabled = survival_core::select_item_on_page(g_select_item, g_select_page) &&
                                select_item_enabled(st, g_select_item);
        cpu::call(fn_btn_set_enabled, {g_select_ok_btn, ok_enabled ? 1u : 0u});
    }
}

// Turns the open Survival / Chapter Select page and moves the keyboard highlight to the selected card, or to
// a page arrow when every card on the new page is locked.
void turn_select_page(u32 menu, int dir, bool step_back) {
    const MainMenuState st = g_active_select_state;
    const int pages = survival_core::select_page_count(select_total_items(st));
    const int next_page = std::clamp(g_select_page + dir, 0, pages - 1);
    if (next_page == g_select_page) return;
    g_select_page = next_page;
    g_select_item = survival_core::select_item_for_page(
        g_select_item, g_select_page,
        select_item_enabled(st, survival_core::select_item_index(g_select_page, 0)),
        select_item_enabled(st, survival_core::select_item_index(g_select_page, 1)), step_back);
    refresh_select_screen(menu);
    patches::play_page_sound();
    if (g_select_item != survival_core::kNoSelectItem) {
        menu_nav::request_focus({g_select_item % survival_core::kCardsPerPage ? "BTN_CARD_1" : "BTN_CARD_0"});
    } else if (dir > 0) {
        menu_nav::request_focus({"BTN_PAGE_RIGHT", "BTN_PAGE_LEFT"});
    } else {
        menu_nav::request_focus({"BTN_PAGE_LEFT", "BTN_PAGE_RIGHT"});
    }
}

void enter_select_screen(u32 menu, MainMenuState target, int initial_item = -1) {
    if (!fn_menu_state_transition) return;
    if (target == MainMenuState::ChapterSelect) {
        g_unlocked_chapters = std::clamp(query_unlocked_chapters_for_profile(menu), 0,
                                         int(survival_core::kChapters.size()));
    }
    int item = initial_item;
    if (!select_item_enabled(target, item)) {
        item = -1;
        const int total = select_total_items(target);
        for (int i = 0; i < total; ++i) {
            if (select_item_enabled(target, i)) {
                item = i;
                break;
            }
        }
    }
    g_select_item = item;
    g_select_page = item >= 0 ? (item / survival_core::kCardsPerPage) : 0;
    cpu::call(fn_menu_state_transition, {menu, static_cast<u32>(target)});
}

void launch_select_item(MainMenuState st, int item_idx) {
    if (!select_item_enabled(st, item_idx)) return;
    if (st == MainMenuState::ChapterSelect) {
        std::lock_guard lk(g_mu);
        g_pending_launch_chapter = survival_core::kChapters[std::size_t(item_idx)].level_id;
        g_pending_launch_arena = 0;
        return;
    }
    launch_arena(item_idx + 1, st == MainMenuState::SurvivalSelectTimed);
}

void confirm_play_mode_choice(u32 menu, PlayModeChoice choice) {
    switch (choice) {
    case PlayModeChoice::Story:
        trigger_story_for_selected_profile(menu);
        break;
    case PlayModeChoice::Chapter:
        enter_select_screen(menu, MainMenuState::ChapterSelect);
        break;
    case PlayModeChoice::Endless:
        enter_select_screen(menu, MainMenuState::SurvivalSelectEndless);
        break;
    case PlayModeChoice::Timed:
        enter_select_screen(menu, MainMenuState::SurvivalSelectTimed);
        break;
    }
}

u32 make_arrow_button(u32 name_ws, u32 entity_sp) {
    if (!fn_arrow_btn_ctor) return 0;
    const u32 obj = alloc_game_mem(kArrowButtonSize);
    if (!obj) return 0;
    cpu::call(fn_arrow_btn_ctor, {obj, name_ws, 0, entity_sp});
    return obj;
}

void draw_texpack_image(u32 sg, u32 texpack, const char* image_path, float x0, float y0, float x1, float y1,
                        u32 color) {
    if (!fn_texpack_get_image || !fn_sg_draw_image || !fn_sg_set_color || sg < kMinValidGuestPtr ||
        texpack < kMinValidGuestPtr) {
        return;
    }
    static u32 img_sp = 0;
    if (!img_sp) img_sp = mem::data_alloc(12, 4);
    mem::w32(img_sp, 0);
    mem::w32(img_sp + 4, 0);
    cpu::call(fn_texpack_get_image, {img_sp, texpack, cached_guest_wstring(image_path)});
    if (mem::r32(img_sp) >= kMinValidGuestPtr) {
        cpu::call(fn_sg_set_color, {sg, color});
        u32 bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        std::memcpy(&bx0, &x0, 4);
        std::memcpy(&by0, &y0, 4);
        std::memcpy(&bx1, &x1, 4);
        std::memcpy(&by1, &y1, 4);
        cpu::call(fn_sg_draw_image, {sg, img_sp, bx0, by0, bx1, by1});
    }
    if (fn_sp_teximg_dtor) cpu::call(fn_sp_teximg_dtor, {img_sp});
}

void on_widget_handler_draw_widgets(cpu::Ctx& c) {
    if (!is_select_state(static_cast<u32>(g_active_select_state))) return;
    if (g_main_menu < kMinValidGuestPtr || !fn_btn_get_active_rect || !fn_sg_push || !fn_sg_pop ||
        !fn_sg_set_blending) {
        return;
    }
    const u32 wh = c.reg(0);
    const u32 sg = c.reg(1);
    if (wh < kMinValidGuestPtr || sg < kMinValidGuestPtr ||
        !mem::range_mapped(wh + kWidgetHandlerLayoutOffset, 4) ||
        !mem::range_mapped(g_main_menu + kMainMenuCheckpointsPackOffset, 4)) {
        return;
    }
    const u32 root_lay = mem::r32(wh + kWidgetHandlerLayoutOffset);
    if (root_lay < kMinValidGuestPtr) return;
    const std::string root_id = read_guest_wstring(root_lay + kLayoutIdOffset);
    if (root_id != "UI_SURVIVAL_SELECT_ENDLESS" && root_id != "UI_SURVIVAL_SELECT_TIMED" &&
        root_id != "UI_CHAPTER_SELECT") {
        return;
    }

    const u32 ui_pack = mem::r32(wh + kWidgetHandlerTexturePackOffset);
    const u32 ck_pack = mem::r32(g_main_menu + kMainMenuCheckpointsPackOffset);
    float root_alpha = 1.0f;
    if (mem::range_mapped(root_lay + kLayoutAlphaOffset, 4)) {
        const u32 abits = mem::r32(root_lay + kLayoutAlphaOffset);
        std::memcpy(&root_alpha, &abits, 4);
        if (!std::isfinite(root_alpha)) root_alpha = 1.0f;
    }
    const u32 alpha_u8 = u32(std::clamp(int(std::lround(root_alpha * 255.0f)), 0, 255));
    if (alpha_u8 == 0) return;

    static u32 rect_buf = 0;
    if (!rect_buf) rect_buf = mem::data_alloc(16, 8);
    const int total = select_total_items(g_active_select_state);
    const bool is_chapter = (g_active_select_state == MainMenuState::ChapterSelect);

    for (int slot = 0; slot < survival_core::kCardsPerPage; ++slot) {
        const u32 btn = g_select_card_btns[std::size_t(slot)];
        const u32 ent = g_select_card_entities[std::size_t(slot)];
        const int item_idx = survival_core::select_item_index(g_select_page, slot);
        if (btn < kMinValidGuestPtr || ent < kMinValidGuestPtr || item_idx < 0 || item_idx >= total) continue;

        const u32 card_lay = get_sublayout_layout(ent);
        const u32 on_lay = get_sublayout_layout(get_child_entity(card_lay, "BTN_ON"));
        const u32 thumb_ent = get_child_entity(on_lay, "THUMBNAIL_REGION");
        if (thumb_ent < kMinValidGuestPtr || !mem::range_mapped(thumb_ent, 4)) continue;
        const u32 tvt = mem::r32(thumb_ent);
        if (tvt < kMinValidGuestPtr || !mem::range_mapped(tvt + kEntityVtblGetRectSlot, 4)) continue;
        const u32 fn_get_rect = mem::r32(tvt + kEntityVtblGetRectSlot);
        if (fn_get_rect < kMinValidGuestPtr) continue;

        cpu::call(fn_btn_get_active_rect, {rect_buf, btn});
        const u32 cx = mem::r32(rect_buf);
        const u32 cy = mem::r32(rect_buf + 4);
        const u32 cw = mem::r32(rect_buf + 8);
        const u32 ch = mem::r32(rect_buf + 12);
        cpu::call(fn_get_rect, {rect_buf, thumb_ent, cx, cy, cw, ch});

        float r[4] = {};
        std::memcpy(r, mem::host(rect_buf), 16);
        if (!std::isfinite(r[0]) || !std::isfinite(r[1]) || !std::isfinite(r[2]) || !std::isfinite(r[3]) ||
            r[2] <= 1.0f || r[3] <= 1.0f) {
            continue;
        }
        const float tx0 = r[0], ty0 = r[1], tx1 = r[0] + r[2], ty1 = r[1] + r[3];
        const bool locked = is_chapter && !select_item_enabled(g_active_select_state, item_idx);
        const bool selected = !locked && (item_idx == g_select_item);
        const char* thumb_path = is_chapter ? survival_core::kChapters[std::size_t(item_idx)].thumbnail
                                            : survival_core::kArenas[std::size_t(item_idx)].thumbnail;
        const u32 full_white = (alpha_u8 << 24) | 0x00ffffffu;
        const u32 thumb_col = locked ? ((alpha_u8 << 24) | 0x00606060u) : full_white;

        cpu::call(fn_sg_push, {sg});
        cpu::call(fn_sg_set_blending, {sg, kSpriteGraphicsAlphaBlend});
        if (ck_pack >= kMinValidGuestPtr) {
            draw_texpack_image(sg, ck_pack, thumb_path, tx0, ty0, tx1, ty1, thumb_col);
        }
        if (ui_pack >= kMinValidGuestPtr) {
            const char* frame_path =
                selected ? "framework_mainmenu/prfl_on_frame.tif" : "framework_mainmenu/prfl_off_frame.tif";
            draw_texpack_image(sg, ui_pack, frame_path, tx0, ty0, tx1, ty1, full_white);
            if (locked) {
                const bool ipad_art = ipad_menu_art_available();
                const float lw = ipad_art ? kChapterLockIconSize : survival_core::kAndroidLockIconW;
                const float lh = ipad_art ? kChapterLockIconSize : survival_core::kAndroidLockIconH;
                const float lx0 = tx0 + (r[2] - lw) * 0.5f;
                const float ly0 = ty0 + (r[3] - lh) * 0.5f;
                draw_texpack_image(sg, ui_pack, ipad_art ? "icons/icon_lock.tif" : survival_core::kAndroidLockIcon,
                                   lx0, ly0, lx0 + lw, ly0 + lh, full_white);
            }
        }
        cpu::call(fn_sg_pop, {sg});
    }
}

void on_get_layout_widget(cpu::Ctx& c) {
    const u32 sret_out = c.reg(0);
    const u32 layout_sp = c.reg(1);
    const u32 entity_sp = c.reg(2);
    if (layout_sp < kMinValidGuestPtr || entity_sp < kMinValidGuestPtr ||
        !mem::range_mapped(layout_sp, 4) || !mem::range_mapped(entity_sp, 4)) return;
    const u32 layout = mem::r32(layout_sp);
    const u32 entity = mem::r32(entity_sp);
    if (layout < kMinValidGuestPtr || entity < kMinValidGuestPtr) return;
    const std::string lid = read_guest_wstring(layout + kLayoutIdOffset);
    if (!fn_entity_get_id) return;
    const u32 name_ws = cpu::call(fn_entity_get_id, {entity});
    const std::string name = read_guest_wstring(name_ws);

    if (lid == "UI_PLAY") {
        if (name == "INFO_DESCRIPTIONS") {
            g_play_info_sublayout = entity;
            return;
        }
        int mode_idx = -1;
        if (name == "BTN_STORY") mode_idx = static_cast<int>(PlayModeChoice::Story);
        else if (name == "BTN_CHAPTER") mode_idx = static_cast<int>(PlayModeChoice::Chapter);
        else if (name == "BTN_ENDLESS" && g_arena_count > 0) mode_idx = static_cast<int>(PlayModeChoice::Endless);
        else if (name == "BTN_TIMED" && g_arena_count > 0) mode_idx = static_cast<int>(PlayModeChoice::Timed);

        if (mode_idx >= 0) {
            if (g_arena_count > 0 && fn_large_btn_ctor && fn_sp_widget_from_large) {
                const u32 obj = alloc_game_mem(kLargeButtonSize);
                if (!obj) return;
                cpu::call(fn_large_btn_ctor, {obj, name_ws, 0, entity_sp});
                g_play_mode_btns[std::size_t(mode_idx)] = obj;
                cpu::call(fn_sp_widget_from_large, {sret_out, obj});
                cpu::skip_function(c, sret_out);
                return;
            }
            if (g_arena_count == 0 && fn_stretch_btn_ctor && fn_sp_widget_from_stretch) {
                const u32 obj = alloc_game_mem(kStretchButtonSize);
                if (!obj) return;
                cpu::call(fn_stretch_btn_ctor, {obj, name_ws, 0, entity_sp});
                if (mode_idx == static_cast<int>(PlayModeChoice::Story)) {
                    set_stretch_button_localized_text(obj, "BTN_STORY", "Story");
                } else if (mode_idx == static_cast<int>(PlayModeChoice::Chapter)) {
                    set_stretch_button_localized_text(obj, "CHAP_SEL", "Replay Chapter");
                }
                g_play_mode_btns[std::size_t(mode_idx)] = obj;
                cpu::call(fn_sp_widget_from_stretch, {sret_out, obj});
                cpu::skip_function(c, sret_out);
                return;
            }
        }
        if ((name == "BTN_OK" || name == "BTN_BACK") && fn_small_btn_ctor && fn_small_btn_set_icon &&
            fn_sp_widget_from_small) {
            const u32 obj = alloc_game_mem(kSmallButtonSize);
            if (!obj) return;
            cpu::call(fn_small_btn_ctor, {obj, name_ws, 0, entity_sp});
            const SmallButtonIcon icon = (name == "BTN_OK") ? SmallButtonIcon::Ok : SmallButtonIcon::Back;
            cpu::call(fn_small_btn_set_icon, {obj, static_cast<u32>(icon)});
            cpu::call(fn_sp_widget_from_small, {sret_out, obj});
            cpu::skip_function(c, sret_out);
            return;
        }
        return;
    }

    if ((lid == "UI_OPTIONS_MAIN" || lid == "HUD_OPTIONS") && (name == "BTN_ARROW_LEFT" || name == "BTN_ARROW_RIGHT")) {
        // The game reuses the layout, so an arrow hidden when Options was last closed would stay hidden: the new
        // button counts as shown already and is only shown again after having been disabled.
        set_entity_vis_flag(entity, true);
    }
    if (lid == "HUD_OPTIONS" && (name == "BTN_ARROW_LEFT" || name == "BTN_ARROW_RIGHT") && fn_sp_widget_from_small) {
        const u32 obj = make_arrow_button(name_ws, entity_sp);
        if (!obj) return;
        patches::set_pause_options_arrow(name == "BTN_ARROW_RIGHT" ? 1 : 0, obj);
        cpu::call(fn_sp_widget_from_small, {sret_out, obj});
        cpu::skip_function(c, sret_out);
        return;
    }

    if (lid == "UI_SURVIVAL_SELECT_ENDLESS" || lid == "UI_SURVIVAL_SELECT_TIMED" || lid == "UI_CHAPTER_SELECT") {
        if ((name == "BTN_BACK" || name == "BTN_OK" || name == "BTN_HOME") && fn_small_btn_ctor &&
            fn_small_btn_set_icon && fn_sp_widget_from_small) {
            const u32 obj = alloc_game_mem(kSmallButtonSize);
            if (!obj) return;
            cpu::call(fn_small_btn_ctor, {obj, name_ws, 0, entity_sp});
            SmallButtonIcon icon = SmallButtonIcon::Ok;
            if (name == "BTN_BACK") icon = SmallButtonIcon::Back;
            else if (name == "BTN_HOME") icon = SmallButtonIcon::Home;
            else if (name == "BTN_OK") g_select_ok_btn = obj;
            cpu::call(fn_small_btn_set_icon, {obj, static_cast<u32>(icon)});
            cpu::call(fn_sp_widget_from_small, {sret_out, obj});
            cpu::skip_function(c, sret_out);
            return;
        }
        if ((name == "BTN_PAGE_LEFT" || name == "BTN_PAGE_RIGHT") && fn_sp_widget_from_small) {
            const u32 obj = make_arrow_button(name_ws, entity_sp);
            if (!obj) return;
            if (name == "BTN_PAGE_LEFT") {
                g_select_arrow_left_btn = obj;
                g_select_arrow_left_ent = entity;
            } else {
                g_select_arrow_right_btn = obj;
                g_select_arrow_right_ent = entity;
            }
            cpu::call(fn_sp_widget_from_small, {sret_out, obj});
            cpu::skip_function(c, sret_out);
            return;
        }
        int slot = -1;
        if (name == "BTN_CARD_0") slot = 0;
        else if (name == "BTN_CARD_1") slot = 1;
        if (slot >= 0 && fn_sp_widget_from_small) {
            const u32 obj = make_arrow_button(name_ws, entity_sp);
            if (!obj) return;
            g_select_card_btns[std::size_t(slot)] = obj;
            g_select_card_entities[std::size_t(slot)] = entity;
            cpu::call(fn_sp_widget_from_small, {sret_out, obj});
            cpu::skip_function(c, sret_out);
            return;
        }
        return;
    }
}

void clear_custom_menu_widgets() {
    g_play_mode_btns = {};
    g_play_info_sublayout = 0;
    g_play_menu_needs_init = false;
    g_select_card_btns = {};
    g_select_card_entities = {};
    g_select_arrow_left_btn = 0;
    g_select_arrow_left_ent = 0;
    g_select_arrow_right_btn = 0;
    g_select_arrow_right_ent = 0;
    g_select_ok_btn = 0;
    g_select_needs_init = false;
}

void on_main_menu_clear_layout(cpu::Ctx&) {
    clear_custom_menu_widgets();
}

bool is_non_story_session() {
    return g_active.load(std::memory_order_relaxed) ||
           g_pending_survival.load(std::memory_order_relaxed) ||
           g_chapter_replay_active.load(std::memory_order_relaxed) ||
           g_pending_chapter_replay.load(std::memory_order_relaxed);
}

void clear_profile_chapter_replay_flags() {
    if (!fn_settings_inst || !fn_settings_get_profile) return;
    const u32 settings = cpu::call(fn_settings_inst, {});
    if (settings < kMinValidGuestPtr) return;
    for (int slot = 0; slot < kProfileSlotCount; ++slot) {
        const u32 sp_ptr = cpu::call(fn_settings_get_profile, {settings, u32(slot)});
        if (sp_ptr < kMinValidGuestPtr || !mem::range_mapped(sp_ptr, 4)) continue;
        const u32 save = mem::r32(sp_ptr);
        if (save >= kMinValidGuestPtr && mem::range_mapped(save + kSaveGameChapterReplayOffset, 1)) {
            mem::w8(save + kSaveGameChapterReplayOffset, 0);
        }
    }
}

// More than the iPad's 4: the oldest item that goes may be a Power Node, which is kept for Story here.
void set_item_limit() {
    if (!fn_tweaks_get) return;
    const u32 limit = cpu::call(fn_tweaks_get) + kTweaksMaxItemsOffset;
    if (mem::range_mapped(limit, 4)) mem::w32(limit, survival_core::kMaxItemsOnGround);
}

// The difficulty that GameObjectPlayable::updateAutoHealthRefill goes by.
bool is_nightmare() {
    if (!fn_settings_inst || !fn_settings_get_current_profile || !fn_save_get_difficulty) return false;
    const u32 profile = cpu::call(fn_settings_get_current_profile, {cpu::call(fn_settings_inst, {})});
    if (profile < kMinValidGuestPtr || !mem::range_mapped(profile, 4) || !mem::r32(profile)) return false;
    return game::difficulty_from_int(int(cpu::call(fn_save_get_difficulty, {mem::r32(profile)}))) ==
           game::Difficulty::Nightmare;
}

// GameObjectPlayable::updateAutoHealthRefill(int ms): in Endless, only combos restore health, as on the iPad.
// The function itself does nothing on Nightmare.
void on_health_refill(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    {
        std::lock_guard lk(g_mu);
        if (g_sched.is_timed()) return;
    }
    const u32 since_hit = c.reg(0) + kPlayerSinceHitOffset;
    mem::w32(since_hit, mem::r32(since_hit) + c.reg(1));  // all else that it does
    cpu::skip_function(c, 0);
}

// GameWorld::updateObjectsPostCamera clamps camera/fog range to 50 m and then takes
// max(range, *(float*)(Tweaks::get() + 0x374)). Raising that floor to 120 m while in
// Survival Mode keeps far-wall enemies awake across large arenas (Miner Threat, No Pressure)
// without changing fog or Story Mode behavior; the original value is restored on exit.
void apply_survival_update_range(bool enable) {
    if (!fn_tweaks_get) return;
    const u32 tw = cpu::call(fn_tweaks_get);
    if (tw < kMinValidGuestPtr || !mem::range_mapped(tw + kTweaksMinUpdateRangeOffset, 4)) return;
    if (enable) {
        if (!g_saved_update_range_valid) {
            g_saved_update_range_bits = mem::r32(tw + kTweaksMinUpdateRangeOffset);
            g_saved_update_range_valid = true;
        }
        u32 bits = 0;
        std::memcpy(&bits, &kSurvivalUpdateRangeMeters, 4);
        if (mem::r32(tw + kTweaksMinUpdateRangeOffset) != bits) {
            float prev_val = 0.0f;
            const u32 prev_bits = mem::r32(tw + kTweaksMinUpdateRangeOffset);
            std::memcpy(&prev_val, &prev_bits, 4);
            mem::w32(tw + kTweaksMinUpdateRangeOffset, bits);
            LOGI("[survival] raised active object update range %.1fm -> %.1fm", prev_val, kSurvivalUpdateRangeMeters);
        }
    } else if (g_saved_update_range_valid) {
        mem::w32(tw + kTweaksMinUpdateRangeOffset, g_saved_update_range_bits);
        g_saved_update_range_valid = false;
    }
}

// Loads the selected active profile's checkpoint/level save into memory and sets EA's native
// SaveGame::m_isChapterReplay flag (+0xe2) so the hero's weapons, upgrades, RIG stats, credits,
// and inventory carry into a Chapter Replay or Survival arena at its starting spawn point
// without touching the profile's Story progress on disk.
bool prepare_profile_carryover(int* slot_out) {
    if (slot_out) *slot_out = kNoProfileSelected;
    if (!fn_settings_inst || !fn_settings_profile_active || !fn_settings_get_profile) return false;

    int slot = kNoProfileSelected;
    if (g_main_menu >= kMinValidGuestPtr && mem::range_mapped(g_main_menu + kMainMenuSelectedProfileOffset, 4)) {
        slot = int(mem::r32(g_main_menu + kMainMenuSelectedProfileOffset));
    } else if (g_selected_profile_slot >= 0 && g_selected_profile_slot < kProfileSlotCount) {
        slot = g_selected_profile_slot;
    } else if (g_active.load(std::memory_order_relaxed)) {
        return false;  // Replay of a run without a slot: again without one
    } else if (fn_settings_get_profile_index) {
        slot = int(cpu::call(fn_settings_get_profile_index, {cpu::call(fn_settings_inst, {})}));
    }
    if (slot < 0 || slot >= kProfileSlotCount) return false;

    const u32 settings = cpu::call(fn_settings_inst, {});
    if (settings < kMinValidGuestPtr) return false;
    if ((cpu::call(fn_settings_profile_active, {settings, u32(slot)}) & 0xffu) == 0) return false;

    if (fn_settings_set_profile_index) {
        cpu::call(fn_settings_set_profile_index, {settings, u32(slot)});
    }
    const u32 sp_ptr = cpu::call(fn_settings_get_profile, {settings, u32(slot)});
    if (sp_ptr < kMinValidGuestPtr || !mem::range_mapped(sp_ptr, 4)) return false;
    const u32 save = mem::r32(sp_ptr);
    if (save < kMinValidGuestPtr || !mem::range_mapped(save + kSaveGameChapterReplayOffset, 1)) return false;

    bool loaded = false;
    if (fn_save_load_checkpoint) {
        loaded = (cpu::call(fn_save_load_checkpoint, {save}) & 0xffu) != 0;
    }
    if (!loaded && fn_save_load_level) {
        loaded = (cpu::call(fn_save_load_level, {save}) & 0xffu) != 0;
    }
    if (!loaded) return false;

    mem::w8(save + kSaveGameChapterReplayOffset, 1);
    g_selected_profile_slot = slot;
    if (slot_out) *slot_out = slot;
    return true;
}

void on_save_get_save_type(cpu::Ctx& c) {
    // Match EA's iPad SaveGame::GetSaveType() chapter-replay behavior: report SaveType::Level (1)
    // during Chapter Select and Survival Mode so GameObjectPlayable::fromSerialized carries over
    // the hero's weapons/upgrades/RIG/inventory while spawning fresh at the level start and
    // ignoring old-chapter actors, doors, objectives, and triggers.
    if (is_non_story_session()) {
        cpu::skip_function(c, static_cast<u32>(SaveType::Level));
    }
}

void on_save_write_blocked(cpu::Ctx& c) {
    // Skip SaveGame::saveCheckpoint and SaveGame::markLevelEnd during Survival Mode and
    // Chapter Replay so neither in-memory profile data nor disk saves are modified.
    if (is_non_story_session()) {
        cpu::skip_function(c, 0);
    }
}

void on_player_to_serialized(cpu::Ctx&) {
    // Match EA's iPad GameObjectPlayable::ToSerialized(): clear the slot's pending Survival credits and
    // power nodes only once Story Mode actually serializes the hero's inventory to a save.
    if (is_non_story_session()) return;
    const int slot = g_story_payout.slot();
    const survival_core::Rewards cleared = g_story_payout.saved();
    if (cleared.empty()) return;
    if (slot >= 0 && slot < kProfileSlotCount) {
        set_pending_survival_rewards(slot, {});
        LOGI("[survival] cleared %d banked Survival credits, %d power nodes for slot %d after Story save",
             cleared.credits, cleared.nodes, slot);
    }
}

// GameObjectPlayable::pickup(Item&, bool): what the player takes from the ground. Inventory::addItem would be too late: the
// game also calls it for the 100 Power Nodes that debugGiveAllWeapons gives when a level starts from a save with cheat_game set.
void on_player_pickup(cpu::Ctx& c) {
    // The iPad saves and clears a "nodes" value next to the waiting Credits, but nothing there ever adds to it, so
    // the node each Brute drops is lost with the run. Count them; the run's hero is a copy that is never saved.
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 item = c.reg(1);
    if (item < kMinValidGuestPtr || !mem::range_mapped(item, kItemStructSize) ||
        mem::r32(item + kItemTypeOffset) != static_cast<u32>(ItemType::PowerNode))
        return;
    const int count = int(std::min(mem::r32(item + kItemCountOffset), kMaxInventoryAmount));
    std::lock_guard lk(g_mu);
    if (g_rewards_banked) return;
    g_nodes_found += count;
    LOGI("[survival] power node picked up (+%d, %d in this run)", count, g_nodes_found);
}

void on_inventory_from_serialized(cpu::Ctx&) {
    // Dying or restarting restores the hero without a level load, which drops rewards paid from the bank but not
    // saved yet. EA's iPad GameObjectPlayable::FromSerialized() pays the credits on every restore; do the same.
    // This function always replaces the credits and power nodes (with 0 if the save has none), so paying again
    // cannot double them.
    g_story_payout.inventory_replaced();
}

void on_settings_clear_profile(cpu::Ctx& c) {
    const int slot = int(c.reg(1));
    if (slot >= 0 && slot < kProfileSlotCount) {
        const survival_core::Rewards pending = get_pending_survival_rewards(slot);
        survival_save::clear(slot);
        if (!pending.empty()) {
            LOGI("[survival] cleared %d pending Survival credits, %d power nodes for deleted profile slot %d",
                 pending.credits, pending.nodes, slot);
        }
    }
}

void maybe_apply_story_survival_rewards(u32 player) {
    if (!g_story_payout.due() || player < kMinValidGuestPtr) return;
    int slot = kNoProfileSelected;
    if (fn_settings_inst && fn_settings_get_profile_index) {
        const u32 settings_obj = cpu::call(fn_settings_inst, {});
        if (settings_obj >= kMinValidGuestPtr) {
            slot = int(cpu::call(fn_settings_get_profile_index, {settings_obj}));
        }
    }
    if (slot < 0 || slot >= kProfileSlotCount) slot = g_selected_profile_slot;
    if (slot < 0 || slot >= kProfileSlotCount) {
        g_story_payout.settle_without_payment();
        return;
    }
    g_selected_profile_slot = slot;
    g_story_payout.settle_without_payment();

    const survival_core::Rewards pending = get_pending_survival_rewards(slot);
    if (pending.empty()) return;

    if (!mem::range_mapped(player + kPlayerInventoryOffset, 4)) return;
    const u32 inv = mem::r32(player + kPlayerInventoryOffset);
    if (inv < kMinValidGuestPtr || !mem::range_mapped(inv + kInventoryNodesOffset, 8)) return;

    const auto add = [inv](u32 offset, int amount) {
        const u32 before = mem::r32(inv + offset);
        // (never lowers what the hero has, which a console command can set above the limit)
        mem::w32(inv + offset, std::max(before, u32(std::min<u64>(kMaxInventoryAmount, u64(before) + u64(amount)))));
        return before;
    };
    const u32 credits_before = add(kInventoryCreditsOffset, pending.credits);
    const u32 nodes_before = add(kInventoryNodesOffset, pending.nodes);
    g_story_payout.paid(slot, pending);
    {
        std::lock_guard lk(g_mu);
        g_story_toast_amount = pending;
        g_story_toast_ms = kStoryToastMs;
        g_story_toast_last_ticks = SDL_GetTicks();
    }
    LOGI("[survival] applied +%d banked Survival credits, +%d power nodes to Story slot %d (credits=%u->%u nodes=%u->%u)",
         pending.credits, pending.nodes, slot, credits_before, mem::r32(inv + kInventoryCreditsOffset), nodes_before,
         mem::r32(inv + kInventoryNodesOffset));
}

void tick_story_toast() {
    std::lock_guard lk(g_mu);
    if (g_story_toast_ms <= 0) return;
    const u32 now = SDL_GetTicks();
    if (!input::controls_active()) {
        g_story_toast_last_ticks = now;
        return;
    }
    int dt = 0;
    if (g_story_toast_last_ticks != 0 && now >= g_story_toast_last_ticks) {
        dt = std::min(int(now - g_story_toast_last_ticks), 250);
    }
    g_story_toast_last_ticks = now;
    g_story_toast_ms = std::max(0, g_story_toast_ms - dt);
    if (g_story_toast_ms == 0) g_story_toast_amount = {};
}

void trigger_level_load_now(int arena_num, survival_core::Mode mode);

void populate_survival_results_layout(u32 results_layout, bool is_timed) {
    if (results_layout < kMinValidGuestPtr) return;
    survival_core::KillBreakdown kb{};
    int limbs = 0, run_combo = 0, run_score = 0, credits = 0, arena_num = 0, slot = 0;
    u64 elapsed_ms = 0;
    {
        std::lock_guard lk(g_mu);
        save_personal_bests_locked();
        bank_survival_rewards_locked();
        kb = g_sched.kill_breakdown();
        limbs = g_sched.limb_dismemberments();
        run_combo = g_sched.best_combo();
        run_score = g_sched.score();
        credits = g_sched.credits_earned();
        elapsed_ms = g_sched.elapsed_ms();
        arena_num = g_active_arena_num;
        slot = g_bests_slot;
    }
    const int best_combo = (arena_num >= 1 && arena_num <= 4) ? std::max(run_combo, get_best_combo(slot, arena_num, is_timed))
                                                              : run_combo;
    const int best_score = (arena_num >= 1 && arena_num <= 4) ? std::max(run_score, get_best_score(slot, arena_num, is_timed))
                                                              : run_score;
    const int best_time_sec = (arena_num >= 1 && arena_num <= 4)
                                  ? std::max(int(elapsed_ms / 1000u), get_best_time_sec(slot, arena_num))
                                  : int(elapsed_ms / 1000u);

    using Format = survival_core::ResultsCount::Format;
    std::vector<survival_core::ResultsCount::Line> lines{
        {"TEXT_AMOUNT_SLASHERS1", kb.slashers},
        {"TEXT_AMOUNT_SLASHERS2", kb.uber_slashers},
        {"TEXT_AMOUNT_LURKERS1", kb.lurkers},
        {"TEXT_AMOUNT_LURKERS2", kb.uber_lurkers},
        {"TEXT_AMOUNT_EXPLODERS1", kb.exploders},
        {"TEXT_AMOUNT_EXPLODERS2", kb.uber_exploders},
        {"TEXT_AMOUNT_PREGNANTS1", kb.pregnants},
        {"TEXT_AMOUNT_PREGNANTS2", kb.uber_pregnants},
        {"TEXT_AMOUNT_SWARMS1", kb.swarms},
        {"TEXT_AMOUNT_SWARMS2", 0, true, Format::none},  // there is no uber Swarm
        {"TEXT_AMOUNT_BRUTES1", kb.brutes},
        {"TEXT_AMOUNT_BRUTES2", kb.uber_brutes},
        {"TEXT_AMOUNT_LIMB_BONUS", limbs},
        {"TEXT_AMOUNT_COMBO1", run_combo},
        {"TEXT_AMOUNT_COMBO2", best_combo, false},
    };
    if (!is_timed) {
        lines.push_back({"TEXT_AMOUNT_TIME1", std::int64_t(elapsed_ms), true, Format::time});
        lines.push_back({"TEXT_AMOUNT_TIME2", std::int64_t(best_time_sec) * 1000, false, Format::time});
    }
    lines.push_back({"TEXT_AMOUNT_TOTAL1", run_score});
    lines.push_back({"TEXT_AMOUNT_TOTAL2", best_score, false});
    lines.push_back({"TEXT_AMOUNT_CREDITS1", credits});
    for (const auto& line : lines) set_layout_mutable_text(results_layout, line.entity, "");
    g_results_layout = results_layout;
    g_results_skip.store(false, std::memory_order_relaxed);
    g_results_count.start(std::move(lines));
}

void on_layout_data_get_layout(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    if (!g_gw_state_trans_get_layout_ret || c.lr() != g_gw_state_trans_get_layout_ret) return;
    if (read_guest_wstring(c.reg(2)) != "UI_ENDSCREEN_DEAD") return;
    bool is_timed = false;
    {
        std::lock_guard lk(g_mu);
        is_timed = g_sched.is_timed();
    }
    c.set_reg(2, guest::wstring(is_timed ? "UI_SURVIVAL_RESULTS_TIMED" : "UI_SURVIVAL_RESULTS_ENDLESS"));
}

void on_widget_handler_get_layout_widget(cpu::Ctx& c) {
    // LayerGameWorld::stateTransition(3) looks up "BTN_NO" without a null check to assign its
    // back sound. On UI_SURVIVAL_RESULTS_* redirect that lookup to "BTN_HOME".
    if (!g_active.load(std::memory_order_relaxed)) return;
    if (!g_gw_state_trans_btn_no_ret || c.lr() != g_gw_state_trans_btn_no_ret) return;
    c.set_reg(2, guest::wstring("BTN_HOME"));
}

void on_game_world_state_transition(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 target = c.reg(1);
    if (target == static_cast<u32>(GameWorldState::EndScreenFadeIn)) {
        g_results_freeze.store(true, std::memory_order_relaxed);
        std::lock_guard lk(g_mu);
        if (!g_sched.is_run_over()) g_sched.mark_dead();
    } else if (target == static_cast<u32>(GameWorldState::DeadScreen)) {
        // After BackgroundFog finishes fading in, enter Survival Results state (6) instead of
        // Story Dead state (4). The game starts the page's fade at 0 for state 4 but not for 6, and never sets
        // it before: left alone, the page fades in from whatever the memory held (late, or with a NaN never).
        c.set_reg(1, static_cast<u32>(GameWorldState::SurvivalResults));
        const u32 layer = c.reg(0);
        if (layer >= kMinValidGuestPtr && mem::range_mapped(layer + kGameWorldEndScreenFadeOffset, 4)) {
            mem::w32(layer + kGameWorldEndScreenFadeOffset, 0);
        }
    }
}

void on_game_world_get_layout_widget(cpu::Ctx& c) {
    const u32 sret_out = c.reg(0);
    const u32 layer = c.reg(1);
    const u32 layout_sp = c.reg(2);
    const u32 entity_sp = c.reg(3);
    if (layout_sp < kMinValidGuestPtr || entity_sp < kMinValidGuestPtr ||
        !mem::range_mapped(layout_sp, 4) || !mem::range_mapped(entity_sp, 4)) return;
    const u32 layout = mem::r32(layout_sp);
    const u32 entity = mem::r32(entity_sp);
    if (layout < kMinValidGuestPtr || entity < kMinValidGuestPtr || !fn_entity_get_id) return;
    const std::string lid = read_guest_wstring(layout + kLayoutIdOffset);
    const bool is_endless = (lid == "UI_SURVIVAL_RESULTS_ENDLESS");
    const bool is_timed = (lid == "UI_SURVIVAL_RESULTS_TIMED");
    if (!is_endless && !is_timed) return;

    const u32 name_ws = cpu::call(fn_entity_get_id, {entity});
    const std::string name = read_guest_wstring(name_ws);

    if (name == "FOG" && fn_bg_fog_ctor && fn_sp_widget_from_small && fn_sp_widget_default_ctor &&
        layer >= kMinValidGuestPtr && mem::range_mapped(layer + kGameWorldFogOffset, 8)) {
        const u32 fog = alloc_game_mem(kBackgroundFogSize);
        if (fog) {
            cpu::call(fn_bg_fog_ctor, {fog, name_ws, 0, entity_sp});
            static u32 tmp_sp = 0;
            if (!tmp_sp) tmp_sp = mem::data_alloc(12, 4);
            mem::w32(tmp_sp, 0);
            mem::w32(tmp_sp + 4, 0);
            cpu::call(fn_sp_widget_from_small, {tmp_sp, fog});
            if (fn_sp_fog_dtor && mem::r32(layer + kGameWorldFogOffset) != 0) {
                cpu::call(fn_sp_fog_dtor, {layer + kGameWorldFogOffset});
            }
            mem::w32(layer + kGameWorldFogOffset, mem::r32(tmp_sp));
            mem::w32(layer + kGameWorldFogOffset + 4, mem::r32(tmp_sp + 4));
        }
        cpu::call(fn_sp_widget_default_ctor, {sret_out});
        cpu::skip_function(c, sret_out);
        return;
    }

    if ((name == "BTN_REPLAY" || name == "BTN_LEVELS" || name == "BTN_HOME") && fn_sp_widget_from_small) {
        const u32 btn = make_arrow_button(name_ws, entity_sp);
        if (!btn) return;
        cpu::call(fn_sp_widget_from_small, {sret_out, btn});
        cpu::skip_function(c, sret_out);
        return;
    }

    if ((name == "RESULTS_ENDLESS" || name == "RESULTS_TIMED") && fn_sp_widget_default_ctor) {
        populate_survival_results_layout(get_sublayout_layout(entity), is_timed);
        cpu::call(fn_sp_widget_default_ctor, {sret_out});
        cpu::skip_function(c, sret_out);
        return;
    }
}

void on_game_world_string_event(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed) || !fn_gw_state_transition) return;
    const u32 layer = c.reg(0);
    const u32 ev = c.reg(1);
    if (layer < kMinValidGuestPtr || ev < kMinValidGuestPtr ||
        !mem::range_mapped(layer + kGameWorldStateOffset, 4)) return;
    if (mem::r32(layer + kGameWorldStateOffset) != static_cast<u32>(GameWorldState::SurvivalResults)) return;

    const std::string id = read_guest_wstring(ev + kStringIdEventNameOffset);
    if (id == "BTN_REPLAY") {
        cpu::call(fn_gw_state_transition, {layer, static_cast<u32>(GameWorldState::RestartLevel)});
        cpu::skip_function(c, 1);
    } else if (id == "BTN_LEVELS") {
        bool timed = false;
        int arena_num = 1;
        {
            std::lock_guard lk(g_mu);
            timed = g_sched.is_timed();
            arena_num = std::clamp(g_active_arena_num, 1, int(survival_core::kArenas.size()));
        }
        g_return_to_menu_state =
            static_cast<u32>(timed ? MainMenuState::SurvivalSelectTimed : MainMenuState::SurvivalSelectEndless);
        g_return_to_arena_idx = arena_num - 1;
        cpu::call(fn_gw_state_transition, {layer, static_cast<u32>(GameWorldState::QuitToMainMenu)});
        cpu::skip_function(c, 1);
    } else if (id == "BTN_HOME") {
        g_return_to_menu_state = 0;
        cpu::call(fn_gw_state_transition, {layer, static_cast<u32>(GameWorldState::QuitToMainMenu)});
        cpu::skip_function(c, 1);
    }
}

void on_limb_dismemberment(cpu::Ctx&) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(g_mu);
    g_sched.record_limb_dismemberment();  // one limb per call; the argument is the shot's hit ID
}

void on_game_world_fade_out_finished(cpu::Ctx& c) {
    const u32 layer = c.reg(0);
    if (layer < kMinValidGuestPtr || !mem::range_mapped(layer + kGameWorldStateOffset, 4)) return;
    const u32 action = mem::r32(layer + kGameWorldStateOffset);

    // Replay on the results page and Restart in the pause menu: load the arena again. The game would only put its objects
    // back, and the run would go on with the time, the score and the spawn points of before, which are gone.
    if (g_active.load(std::memory_order_relaxed) &&
        (action == static_cast<u32>(GameWorldState::RestartLevel) ||
         action == static_cast<u32>(GameWorldState::RestartCheckpoint))) {
        int arena_num = 0;
        survival_core::Mode mode = survival_core::Mode::Endless;
        {
            std::lock_guard lk(g_mu);
            arena_num = g_active_arena_num;
            mode = g_sched.mode();
        }
        if (arena_num > 0) {
            trigger_level_load_now(arena_num, mode);
            cpu::skip_function(c, 0);
            return;
        }
    }

    // Match EA's iPad LayerGameWorld::OnFadeOutFinished(): when completing a replayed chapter
    // via Chapter Select, return cleanly to the main menu instead of advancing the Story save
    // to the next chapter or rolling credits.
    if (!g_chapter_replay_active.load(std::memory_order_relaxed)) return;
    if (action == static_cast<u32>(GameWorldState::EndLevel) ||
        action == static_cast<u32>(GameWorldState::StartCredits)) {
        mem::w32(layer + kGameWorldStateOffset, static_cast<u32>(GameWorldState::QuitToMainMenu));
        LOGI("[survival] chapter replay finished -> returning to main menu without altering Story save");
    }
}

void on_main_menu_init_widgets(cpu::Ctx& c) {
    const u32 menu = c.reg(0);
    g_main_menu = menu;
    clear_custom_menu_widgets();
    u32 cur_state = 0;
    if (menu >= kMinValidGuestPtr && mem::range_mapped(menu + kMainMenuStateOffset, 4)) {
        cur_state = mem::r32(menu + kMainMenuStateOffset);
    }
    const bool on_play = (cur_state == static_cast<u32>(MainMenuState::PlayModeSelect));
    const bool on_select = is_select_state(cur_state);
    g_play_menu_needs_init = on_play;
    g_select_needs_init = on_select;
    g_active_select_state = on_select ? static_cast<MainMenuState>(cur_state) : MainMenuState::MainMenu;
    g_on_custom_menu.store(on_play || on_select, std::memory_order_relaxed);

    // When returning to the main menu from Survival or Chapter Replay, clear non-story flags
    // and restore SaveGame::m_isChapterReplay to 0 so Story Mode resumes normally.
    survival_sounds::stop();
    g_results_count.stop();
    g_results_freeze.store(false, std::memory_order_relaxed);
    g_layer_game_world = 0;
    reset_story_reward_state(true);
    if (!g_pending_survival.load(std::memory_order_relaxed) &&
        !g_pending_chapter_replay.load(std::memory_order_relaxed)) {
        if (g_active.exchange(false, std::memory_order_relaxed)) {
            std::lock_guard lk(g_mu);
            save_personal_bests_locked();
            bank_survival_rewards_locked();
            g_active_arena_num = 0;
        }
        apply_survival_update_range(false);
        if (g_chapter_replay_active.exchange(false, std::memory_order_relaxed)) {
            std::lock_guard lk(g_mu);
            g_active_chapter_level.clear();
        }
        clear_profile_chapter_replay_flags();
    }
}

void on_main_menu_update_layout(cpu::Ctx& c) {
    const u32 menu = c.reg(0);
    g_main_menu = menu;
    if (menu < kMinValidGuestPtr || !mem::range_mapped(menu + kMainMenuStateOffset, 4)) return;
    const u32 st = mem::r32(menu + kMainMenuStateOffset);

    if (g_play_menu_needs_init) {
        g_play_menu_needs_init = false;
        if (st == static_cast<u32>(MainMenuState::PlayModeSelect)) {
            ensure_header_main_visible(menu);
            if (fn_menu_set_layout_title) {
                cpu::call(fn_menu_set_layout_title, {menu, guest::wstring("//Play")});
            }
            apply_play_mode_selection();
        }
    }
    if (g_select_needs_init) {
        g_select_needs_init = false;
        if (is_select_state(st)) {
            g_active_select_state = static_cast<MainMenuState>(st);
            refresh_select_screen(menu);
        }
    }
}

// BTN_LEVELS on Survival Results: opens the new main menu on Survival Select, as the iPad does
// (Application::StartEndlessSurvivalMenuFromGame creates the menu in that state and selects the profile),
// instead of its fly-in. False = open it as usual.
bool open_menu_on_select(u32 menu) {
    const auto target = static_cast<MainMenuState>(std::exchange(g_return_to_menu_state, 0u));
    const int arena_idx = std::exchange(g_return_to_arena_idx, 0);
    if (!is_select_state(static_cast<u32>(target)) || !fn_menu_set_camera_anim || !fn_menu_state_transition ||
        !fn_settings_inst || !fn_settings_set_profile_index ||
        menu < kMinValidGuestPtr || !mem::range_mapped(menu + kMainMenuSelectedProfileOffset, 4)) {
        return false;
    }
    const u32 settings = cpu::call(fn_settings_inst, {});
    int slot = g_selected_profile_slot;  // none yet when the arena was started with /survival_N or --survival
    if (slot < 0 || slot >= kProfileSlotCount) slot = g_bests_slot;
    // What passing through the profile screen does: the slot is selected and its save is in memory again.
    cpu::call(fn_settings_set_profile_index, {settings, u32(slot)});
    mem::w32(menu + kMainMenuSelectedProfileOffset, u32(slot));
    if (fn_settings_profile_active && fn_settings_get_profile && fn_save_load_checkpoint &&
        (cpu::call(fn_settings_profile_active, {settings, u32(slot)}) & 0xffu) != 0) {
        const u32 sp_ptr = cpu::call(fn_settings_get_profile, {settings, u32(slot)});
        if (sp_ptr >= kMinValidGuestPtr && mem::range_mapped(sp_ptr, 4) && mem::r32(sp_ptr) >= kMinValidGuestPtr) {
            cpu::call(fn_save_load_checkpoint, {mem::r32(sp_ptr)});
        }
    }
    // The camera rests at the monitor that shows these screens; Home pans back from there as always.
    cpu::call(fn_menu_set_camera_anim, {menu, cached_guest_wstring("SELECT_PROFILE_LOOP"), 0u});
    enter_select_screen(menu, target, arena_idx);
    LOGI("[survival] main menu opened on Survival Select (profile=%d arena=%d)", slot, arena_idx + 1);
    return true;
}

void on_main_menu_state_transition(cpu::Ctx& c) {
    const u32 menu = c.reg(0);
    u32 target = c.reg(1);
    g_main_menu = menu;

    if (g_return_to_menu_state != 0 && target == static_cast<u32>(MainMenuState::Reveal) && open_menu_on_select(menu)) {
        cpu::skip_function(c, 0);
        return;
    }

    // The game's Back on the difficulty screen goes to the profiles; Play Mode now sits in between.
    if (target == static_cast<u32>(MainMenuState::Profile) && menu >= kMinValidGuestPtr &&
        mem::range_mapped(menu + kMainMenuStateOffset, 4) &&
        mem::r32(menu + kMainMenuStateOffset) == static_cast<u32>(MainMenuState::Difficulty)) {
        target = static_cast<u32>(MainMenuState::PlayModeSelect);
    }

    if (target == static_cast<u32>(MainMenuState::PlayModeSelect)) {
        if (menu >= kMinValidGuestPtr && mem::range_mapped(menu + kMainMenuStateTimeOffset, 4)) {
            mem::w32(menu + kMainMenuStateOffset, target);
            mem::w32(menu + kMainMenuStateTimeOffset, 0);
        }
        g_play_mode_selected = PlayModeChoice::Story;
        g_active_select_state = MainMenuState::MainMenu;
        g_on_custom_menu.store(true, std::memory_order_relaxed);
        if (fn_menu_set_layout_name) {
            cpu::call(fn_menu_set_layout_name, {menu, guest::wstring("UI_PLAY")});
        }
        cpu::skip_function(c, 0);
        return;
    }

    if (is_select_state(target)) {
        if (menu >= kMinValidGuestPtr && mem::range_mapped(menu + kMainMenuStateTimeOffset, 4)) {
            mem::w32(menu + kMainMenuStateOffset, target);
            mem::w32(menu + kMainMenuStateTimeOffset, 0);
        }
        g_active_select_state = static_cast<MainMenuState>(target);
        g_on_custom_menu.store(true, std::memory_order_relaxed);
        const char* lay = "UI_CHAPTER_SELECT";
        if (target == static_cast<u32>(MainMenuState::SurvivalSelectEndless)) {
            lay = "UI_SURVIVAL_SELECT_ENDLESS";
        } else if (target == static_cast<u32>(MainMenuState::SurvivalSelectTimed)) {
            lay = "UI_SURVIVAL_SELECT_TIMED";
        }
        if (fn_menu_set_layout_name) {
            cpu::call(fn_menu_set_layout_name, {menu, guest::wstring(lay)});
        }
        cpu::skip_function(c, 0);
        return;
    }

    g_active_select_state = MainMenuState::MainMenu;
    g_on_custom_menu.store(false, std::memory_order_relaxed);
}

void on_main_menu_string_event(cpu::Ctx& c) {
    const u32 menu = c.reg(0);
    const u32 ev = c.reg(1);
    g_main_menu = menu;
    if (menu < kMinValidGuestPtr || ev < kMinValidGuestPtr ||
        !mem::range_mapped(menu + kMainMenuStateOffset, 4)) return;
    const u32 state = mem::r32(menu + kMainMenuStateOffset);
    const std::string id = read_guest_wstring(ev + kStringIdEventNameOffset);

    if (state == static_cast<u32>(MainMenuState::Profile) && id == "BTN_OK") {
        if (mem::range_mapped(menu + kMainMenuSelectedProfileOffset, 4)) {
            const int slot = int(mem::r32(menu + kMainMenuSelectedProfileOffset));
            if (slot >= 0 && slot < kProfileSlotCount) {
                g_selected_profile_slot = slot;
                if (fn_settings_inst && fn_settings_set_profile_index) {
                    cpu::call(fn_settings_set_profile_index, {cpu::call(fn_settings_inst, {}), u32(slot)});
                }
            }
        }
        if (fn_menu_state_transition) {
            cpu::call(fn_menu_state_transition, {menu, static_cast<u32>(MainMenuState::PlayModeSelect)});
            cpu::skip_function(c, 1);
        }
        return;
    }

    if (state == static_cast<u32>(MainMenuState::PlayModeSelect)) {
        if (id == "BTN_BACK") {
            if (fn_menu_state_transition) {
                cpu::call(fn_menu_state_transition, {menu, static_cast<u32>(MainMenuState::Profile)});
            }
            cpu::skip_function(c, 1);
            return;
        }
        if (id == "BTN_OK") {
            confirm_play_mode_choice(menu, g_play_mode_selected);
            cpu::skip_function(c, 1);
            return;
        }

        int clicked = -1;
        if (id == "BTN_STORY") clicked = static_cast<int>(PlayModeChoice::Story);
        else if (id == "BTN_CHAPTER") clicked = static_cast<int>(PlayModeChoice::Chapter);
        else if (id == "BTN_ENDLESS" && g_arena_count > 0) clicked = static_cast<int>(PlayModeChoice::Endless);
        else if (id == "BTN_TIMED" && g_arena_count > 0) clicked = static_cast<int>(PlayModeChoice::Timed);

        if (clicked >= 0) {
            const auto choice = static_cast<PlayModeChoice>(clicked);
            if (choice == g_play_mode_selected) {
                confirm_play_mode_choice(menu, choice);
            } else {
                g_play_mode_selected = choice;
                apply_play_mode_selection();
            }
            cpu::skip_function(c, 1);
        }
        return;
    }

    if (!is_select_state(state)) return;
    const auto st = static_cast<MainMenuState>(state);

    if (id == "BTN_BACK") {
        if (fn_menu_state_transition) {
            cpu::call(fn_menu_state_transition, {menu, static_cast<u32>(MainMenuState::PlayModeSelect)});
        }
        cpu::skip_function(c, 1);
        return;
    }
    if (id == "BTN_HOME") {
        if (fn_menu_state_transition) {
            cpu::call(fn_menu_state_transition, {menu, static_cast<u32>(MainMenuState::MainMenu)});
        }
        cpu::skip_function(c, 1);
        return;
    }
    if (id == "BTN_PAGE_LEFT" || id == "BTN_PAGE_RIGHT") {
        turn_select_page(menu, id == "BTN_PAGE_RIGHT" ? 1 : -1, false);
        cpu::skip_function(c, 1);
        return;
    }
    if (id == "BTN_OK") {
        if (survival_core::select_item_on_page(g_select_item, g_select_page)) {
            launch_select_item(st, g_select_item);
        }
        cpu::skip_function(c, 1);
        return;
    }
    if (id == "BTN_CARD_0" || id == "BTN_CARD_1") {
        const int slot = (id == "BTN_CARD_1") ? 1 : 0;
        const int item_idx = survival_core::select_item_index(g_select_page, slot);
        if (select_item_enabled(st, item_idx)) {
            if (item_idx == g_select_item) {
                launch_select_item(st, item_idx);
            } else {
                g_select_item = item_idx;
                refresh_select_screen(menu);
            }
        }
        cpu::skip_function(c, 1);
    }
}

survival_core::EnemyKind enemy_kind(u32 obj) {
    // GameObject::m_type is stored at +0x28 (verified in GameWorld::getObjectAliveCount).
    return obj >= kMinValidGuestPtr && mem::range_mapped(obj + kGameObjectTypeOffset, 4)
               ? static_cast<survival_core::EnemyKind>(mem::r32(obj + kGameObjectTypeOffset))
               : survival_core::EnemyKind::Unknown;
}

void add_combo_hit(const char* what, u32 target, int hit_id = survival_core::kNoHitId) {
    std::unique_lock lk(g_mu);
    const int before = g_sched.combo();
    g_pending_heal_hp += g_sched.record_hit(hit_id);
    const int combo = g_sched.combo();
    if (combo == before) return;
    if (dev::active()) {
        LOGI("[survival] hit: combo=%d by=%s target=%08x limbs=%d", combo, what, target,
             g_sched.limb_dismemberments());
    }
    for (const auto& level : survival_core::Scheduler::kComboLevels) {
        if (combo == level.hits) {
            LOGI("[survival] combo %d hits: +%d credits, %s", combo, level.credits,
                 g_sched.is_timed() ? survival_core::format_time_bonus(level.time_ms).c_str()
                                    : ("+" + std::to_string(g_sched.heals() ? level.health : 0) + " health").c_str());
        }
    }
    const bool timed = g_sched.is_timed(), heals = g_sched.heals();
    lk.unlock();
    survival_hud::combo_hit(combo, timed, heals, target, enemy_kind(target));
    for (const auto sound : survival_sounds::for_hit(combo, timed, heals)) survival_sounds::play(sound);
}

void record_enemy_death(u32 obj) {
    const survival_core::EnemyKind kind = enemy_kind(obj);
    const bool is_brute = survival_core::is_brute_enemy(kind);
    const u32 age_ms = obj >= kMinValidGuestPtr && mem::range_mapped(obj + kGameObjectAgeMsOffset, 4)
                           ? mem::r32(obj + kGameObjectAgeMsOffset)
                           : 0u;
    int kills_now = 0;
    int score_now = 0;
    int credits_now = 0;
    int best_combo_now = 0;
    int limbs_now = 0;
    bool counts = false, timed = false;
    const int alive_ms = int(std::min<u32>(age_ms, u32(std::numeric_limits<int>::max())));
    {
        std::lock_guard lk(g_mu);
        const u64 now_ms = g_sched.elapsed_ms();
        auto it = g_counted_deaths.find(obj);
        // Several hooks see the same death, some only once its animation ends. An enemy that already existed at the
        // counted death is that one; a younger enemy has reused its address.
        if (it != g_counted_deaths.end() &&
            now_ms < it->second + std::max<u64>(kDeathDedupWindowMs, age_ms)) {
            return;
        }
        g_counted_deaths[obj] = now_ms;
        if (g_counted_deaths.size() > kDeathDedupPruneThreshold) {
            for (auto p = g_counted_deaths.begin(); p != g_counted_deaths.end();) {
                if (now_ms >= p->second + kDeathDedupPruneAgeMs) p = g_counted_deaths.erase(p);
                else ++p;
            }
        }
        counts = !g_sched.is_run_over();
        timed = g_sched.is_timed();
        g_sched.record_kill(kind, alive_ms);
        kills_now = g_sched.kills();
        score_now = g_sched.score();
        credits_now = g_sched.credits_earned();
        best_combo_now = g_sched.best_combo();
        limbs_now = g_sched.limb_dismemberments();
    }
    if (counts) {
        const int brute_credits = survival_core::Scheduler::brute_credits(kind, alive_ms);
        survival_hud::kill(timed, obj, kind, brute_credits, alive_ms < survival_core::Scheduler::kBruteQuickKillMs);
        if (timed) survival_sounds::play(survival_sounds::Sound::time);
        if (brute_credits > 0) survival_sounds::play(survival_sounds::Sound::credits);
    }
    if (kills_now <= 5) {
        LOGI("[survival] kill #%d (type=0x%x brute=%d score=%d credits=%d best_combo=%d limbs=%d)", kills_now,
             static_cast<u32>(kind), is_brute ? 1 : 0, score_now, credits_now, best_combo_now, limbs_now);
    } else {
        LOGD("[survival] kill #%d (type=0x%x brute=%d score=%d credits=%d best_combo=%d limbs=%d)", kills_now,
             static_cast<u32>(kind), is_brute ? 1 : 0, score_now, credits_now, best_combo_now, limbs_now);
    }
}

void on_necromorph_death(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    if (const u32 obj = c.reg(0)) record_enemy_death(obj);
}

// The iPad game gives every explosion its own random hit ID; the Android one leaves it empty. Negative IDs never
// match a shot's.
void on_blast(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 hit = c.reg(1);
    if (!mem::range_mapped(hit, kHitEventSize)) return;
    std::lock_guard lk(g_mu);
    g_blast_ids[mem::r32(hit + kHitEventSourceOffset)] = g_next_blast_id--;
}

// The five places where the iPad game registers a combo hit.
void on_necromorph_damage(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 obj = c.reg(0), hit = c.reg(1);
    if (obj < kMinValidGuestPtr || !mem::range_mapped(obj, 4) || !mem::range_mapped(hit, kHitEventSize)) return;
    if (!(guest::vcall(obj, kGameObjectVtblIsAliveSlot) & 0xffu)) return;
    const auto type = static_cast<survival_core::DamageType>(mem::r32(hit + kHitEventDamageTypeOffset));
    int hit_id = int(mem::r32(hit + kHitEventIdOffset));
    {
        std::lock_guard lk(g_mu);
        if (type == survival_core::DamageType::Explosion) {
            const auto blast = g_blast_ids.find(mem::r32(hit + kHitEventSourceOffset));
            if (blast != g_blast_ids.end()) hit_id = blast->second;
        }
        int& last_hit_id = g_last_hit_ids.try_emplace(obj, survival_core::kNoHitId).first->second;
        if (!survival_core::hit_adds_to_combo(type, hit_id, last_hit_id)) return;
        last_hit_id = hit_id;
    }
    add_combo_hit("damage", obj, type == survival_core::DamageType::Explosion ? hit_id : survival_core::kNoHitId);
}

void on_exploder_damage(cpu::Ctx& c) {
    // Shooting the explosive arm sets it off without reaching GameObjectNecromorph::onDamageReceived.
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 hit = c.reg(1);
    if (!mem::range_mapped(hit, kHitEventSize)) return;
    const auto type = static_cast<survival_core::DamageType>(mem::r32(hit + kHitEventDamageTypeOffset));
    const u32 segment = mem::r32(hit + kHitEventSegmentOffset);
    if (mem::r32(hit + kHitEventZoneOffset) == 3u && (segment == 4u || segment == 5u) &&
        type != survival_core::DamageType::Explosion && type != survival_core::DamageType::Stasis) {
        add_combo_hit("explosive arm", c.reg(0));
    }
}

void on_explosive_hit(cpu::Ctx& c) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 obj = c.reg(0), hit = c.reg(1);
    if (obj < kMinValidGuestPtr || !mem::range_mapped(obj, kExplosiveLastHitIdOffset + 4) ||
        !mem::range_mapped(hit, kHitEventSize)) {
        return;
    }
    const auto type = static_cast<survival_core::DamageType>(mem::r32(hit + kHitEventDamageTypeOffset));
    if (type == survival_core::DamageType::Stasis || type == survival_core::DamageType::Stomp) return;
    const u32 world = mem::r32(obj + kGameObjectWorldOffset);
    if (world < kMinValidGuestPtr || !mem::range_mapped(world + kGameWorldPlayerOffset, 4)) return;
    if (mem::r32(hit + kHitEventSourceOffset) != mem::r32(world + kGameWorldPlayerOffset)) return;
    if (mem::r32(hit + kHitEventIdOffset) != mem::r32(obj + kExplosiveLastHitIdOffset)) {
        add_combo_hit("canister", obj);
    }
}

void on_swarm_removed(cpu::Ctx& c) {
    // SwarmGroup starts with its live count, still including this one: only the last of a group counts.
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 group = c.reg(0);
    if (group >= kMinValidGuestPtr && mem::range_mapped(group, 4) && mem::r32(group) == 1u) {
        add_combo_hit("last swarmer", c.reg(1));
    }
}

void on_player_grapple_state(cpu::Ctx& c) {
    // Winning a Lurker's grab kills it in an animation that reaches none of the death hooks.
    if (!g_active.load(std::memory_order_relaxed) || c.reg(1) != kPlayerGrappleWonState) return;
    const u32 player = c.reg(0);
    if (player < kMinValidGuestPtr || !mem::range_mapped(player + kPlayerGrappleEnemyOffset, 4)) return;
    const u32 enemy = mem::r32(player + kPlayerGrappleEnemyOffset);
    add_combo_hit("grab won", enemy);
    if (enemy) record_enemy_death(enemy);
}

void on_player_die(cpu::Ctx&) {
    if (!g_active.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(g_mu);
    if (!g_sched.is_dead()) {
        g_sched.mark_dead();
        save_personal_bests_locked();
        bank_survival_rewards_locked();
        LOGI("[survival] player died: arena=%d time=%s kills=%d score=%d credits=%d nodes=%d", g_active_arena_num,
             survival_core::format_time(g_sched.elapsed_ms()).c_str(), g_sched.kills(), g_sched.score(),
             g_sched.credits_earned(), g_nodes_found);
    }
}

bool read_guest_obj_pos(u32 obj, objs::Vec3& out) {
    if (obj < kMinValidGuestPtr || !mem::range_mapped(obj, 4)) return false;
    const u32 vt = mem::r32(obj);
    if (vt < kMinValidGuestPtr || !mem::range_mapped(vt + kGameObjectVtblGetPosSlot, 4)) return false;
    const u32 fn_get_pos = mem::r32(vt + kGameObjectVtblGetPosSlot);
    if (fn_get_pos < kMinValidGuestPtr) return false;
    const u32 ptr = cpu::call(fn_get_pos, {obj});
    if (ptr < kMinValidGuestPtr || !mem::range_mapped(ptr, 12)) return false;
    out.x = objs::rf(ptr);
    out.y = objs::rf(ptr + 4);
    out.z = objs::rf(ptr + 8);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool read_guest_obj_up(u32 obj, objs::Vec3& out) {
    if (!fn_obj_get_up || obj < kMinValidGuestPtr) return false;
    static u32 up_buf = 0;
    if (!up_buf) up_buf = mem::data_alloc(16, 4);
    if (!up_buf) return false;
    cpu::call(fn_obj_get_up, {up_buf, obj});
    out.x = objs::rf(up_buf);
    out.y = objs::rf(up_buf + 4);
    out.z = objs::rf(up_buf + 8);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool query_guest_ground_point(u32 world, const objs::Vec3& pos, const objs::Vec3& up, float up_offset, float down_dist,
                              objs::Vec3& out) {
    if (!fn_world_get_ground_point || world < kMinValidGuestPtr) return false;
    static u32 scratch = 0;
    if (!scratch) scratch = mem::data_alloc(48, 16);  // [0..15]=out, [16..31]=pos, [32..47]=up
    if (!scratch) return false;
    auto wf = [](u32 addr, float v) {
        u32 bits = 0;
        std::memcpy(&bits, &v, 4);
        mem::w32(addr, bits);
    };
    const u32 out_ptr = scratch;
    const u32 pos_ptr = scratch + 16;
    const u32 up_ptr = scratch + 32;
    wf(pos_ptr, pos.x);
    wf(pos_ptr + 4, pos.y);
    wf(pos_ptr + 8, pos.z);
    mem::w32(pos_ptr + 12, 0);
    wf(up_ptr, up.x);
    wf(up_ptr + 4, up.y);
    wf(up_ptr + 8, up.z);
    mem::w32(up_ptr + 12, 0);
    u32 up_bits = 0, down_bits = 0;
    std::memcpy(&up_bits, &up_offset, 4);
    std::memcpy(&down_bits, &down_dist, 4);
    cpu::call(fn_world_get_ground_point, {out_ptr, world, pos_ptr, up_ptr, up_bits, down_bits});
    out.x = objs::rf(out_ptr);
    out.y = objs::rf(out_ptr + 4);
    out.z = objs::rf(out_ptr + 8);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

// Probes step-to-step walkable ground continuity along the straight horizontal segment from
// `from_pos` to `to_pos` using GameWorld::getGroundPoint so enemies traverse flat landings +
// ramps cleanly while rejecting direct-chase, path-node picks, or corner-cuts across open pits.
bool has_continuous_walkable_ground(u32 world, const objs::Vec3& from_pos, const objs::Vec3& to_pos,
                                    const objs::Vec3& up) {
    if (!fn_world_get_ground_point || world < kMinValidGuestPtr) return true;
    const float dx = to_pos.x - from_pos.x;
    const float dy = to_pos.y - from_pos.y;
    const float dz = to_pos.z - from_pos.z;
    const float vert = dx * up.x + dy * up.y + dz * up.z;
    const float horiz = std::sqrt(std::max(0.0f, dx * dx + dy * dy + dz * dz - vert * vert));
    if (horiz <= kDirectGroundCheckMinHoriz) return true;

    objs::Vec3 g_from{}, g_to{};
    if (!query_guest_ground_point(world, from_pos, up, 0.5f, 3.0f, g_from) ||
        !query_guest_ground_point(world, to_pos, up, 0.5f, 3.0f, g_to)) {
        return true;
    }
    const float gdx = g_to.x - g_from.x;
    const float gdy = g_to.y - g_from.y;
    const float gdz = g_to.z - g_from.z;
    const float g_vert = gdx * up.x + gdy * up.y + gdz * up.z;
    const float hx = gdx - up.x * g_vert;
    const float hy = gdy - up.y * g_vert;
    const float hz = gdz - up.z * g_vert;
    const float g_horiz = std::sqrt(std::max(0.0f, hx * hx + hy * hy + hz * hz));
    if (g_horiz <= kDirectGroundCheckMinHoriz) return true;

    const int probes =
        std::clamp(int(std::ceil(g_horiz / kDirectGroundProbeSpacing)) - 1, 1, kDirectGroundMaxProbes);
    objs::Vec3 prev = g_from;
    for (int k = 1; k <= probes; ++k) {
        const float t = float(k) / float(probes + 1);
        const float prev_v = (prev.x - g_from.x) * up.x + (prev.y - g_from.y) * up.y + (prev.z - g_from.z) * up.z;
        const objs::Vec3 base = {
            g_from.x + hx * t + up.x * prev_v,
            g_from.y + hy * t + up.y * prev_v,
            g_from.z + hz * t + up.z * prev_v,
        };
        const objs::Vec3 probe_start = {
            base.x + up.x * survival_core::kDirectGroundProbeUp,
            base.y + up.y * survival_core::kDirectGroundProbeUp,
            base.z + up.z * survival_core::kDirectGroundProbeUp,
        };
        objs::Vec3 hit{};
        if (!query_guest_ground_point(world, probe_start, up, 0.0f, survival_core::kDirectGroundProbeDown, hit)) {
            break;
        }
        const float step_delta = (hit.x - base.x) * up.x + (hit.y - base.y) * up.y + (hit.z - base.z) * up.z;
        if (!survival_core::is_direct_ground_offset_walkable(step_delta)) {
            return false;
        }
        prev = hit;
    }
    const float final_delta = (g_to.x - prev.x) * up.x + (g_to.y - prev.y) * up.y + (g_to.z - prev.z) * up.z;
    return survival_core::is_direct_ground_offset_walkable(final_delta);
}

void log_verbose_survival_ai_diag(u32 world, u32 player) {
    if (!logging::g_verbose || world < kMinValidGuestPtr || player < kMinValidGuestPtr) return;
    const u32 now = SDL_GetTicks();
    if (g_last_ai_diag_ticks != 0 && now - g_last_ai_diag_ticks < kVerboseAiDiagIntervalMs) return;
    g_last_ai_diag_ticks = now;

    objs::Vec3 ppos{};
    if (!read_guest_obj_pos(player, ppos)) return;
    static u32 act_ws_buf = 0;
    if (!act_ws_buf) act_ws_buf = mem::data_alloc(kGuestWstringStructSize, 4);

    std::string summary;
    int count = 0;
    for (u32 obj : objs::world_objects(world)) {
        if (obj < kMinValidGuestPtr || !mem::range_mapped(obj, kNecromorphBehaviourOffset + 4)) continue;
        const u32 type = mem::r32(obj + kGameObjectTypeOffset);
        if (type < static_cast<u32>(survival_core::EnemyKind::Brute) ||
            type > static_cast<u32>(survival_core::EnemyKind::UberSlasher) ||
            type == static_cast<u32>(survival_core::EnemyKind::Swarm)) {
            continue;
        }
        const u32 vt = mem::r32(obj);
        if (vt < kMinValidGuestPtr || !mem::range_mapped(vt + kGameObjectVtblIsAliveSlot, 4)) continue;
        const u32 fn_alive = mem::r32(vt + kGameObjectVtblIsAliveSlot);
        if (fn_alive < kMinValidGuestPtr || (cpu::call(fn_alive, {obj}) & 0xffu) == 0u) continue;
        objs::Vec3 pos{};
        if (!read_guest_obj_pos(obj, pos)) continue;
        const float dx = pos.x - ppos.x, dy = pos.y - ppos.y, dz = pos.z - ppos.z;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        const u32 flags = mem::r32(obj + kGameObjectFlagsOffset);
        std::string act = "?";
        const u32 beh = mem::r32(obj + kNecromorphBehaviourOffset);
        if (beh >= kMinValidGuestPtr && fn_behaviour_get_action_name && act_ws_buf) {
            for (u32 off = 0; off < kGuestWstringStructSize; off += 4) mem::w32(act_ws_buf + off, 0);
            cpu::call(fn_behaviour_get_action_name, {act_ws_buf, beh});
            act = read_guest_wstring(act_ws_buf);
            if (fn_wstring_dealloc) cpu::call(fn_wstring_dealloc, {act_ws_buf});
            if (act.empty()) act = "-";
        }
        char entry[128];
        std::snprintf(entry, sizeof entry, "%s[0x%x d=%.1fm (%.0f,%.0f,%.0f) f=0x%x act=%s]",
                      count > 0 ? " " : "", type, dist, pos.x, pos.y, pos.z, flags, act.c_str());
        summary += entry;
        ++count;
    }
    if (count > 0) {
        LOGD("[survival] ai-diag p=(%.0f,%.0f,%.0f) n=%d: %s", ppos.x, ppos.y, ppos.z, count, summary.c_str());
    }
}

bool is_arm_bl_to(u32 call_addr, u32 target) {
    if (call_addr < kMinValidGuestPtr || !mem::range_mapped(call_addr, 4)) return false;
    const u32 insn = mem::r32(call_addr);
    if ((insn & 0x0f000000u) != 0x0b000000u) return false;
    std::int32_t imm = static_cast<std::int32_t>(insn & 0x00ffffffu);
    if (imm & 0x00800000) imm -= 0x01000000;
    return static_cast<u32>(call_addr + 8u + static_cast<u32>(imm << 2)) == target;
}

void on_slasher_can_attack(cpu::Ctx& c) {
    // Survival Option A: allow Slashers out of melee range (or resuming from idle/strafe) to
    // always chase the player instead of stalling out of LOS behind the 2-attacker slot cap,
    // while keeping close-range startAttack() and EnemyManager::querySlot()/requestSlot() in
    // sync so extra close-range Slashers smoothly strafe instead of abort-looping.
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 lr = c.lr();
    if (lr != g_slasher_chase_can_attack_ret1 && lr != g_slasher_chase_can_attack_ret2) return;
    if (!fn_action_get_player || !fn_player_is_grappling) return;

    const u32 player = cpu::call(fn_action_get_player, {c.reg(0)});
    if (player < kMinValidGuestPtr || !mem::range_mapped(player, 4)) return;
    const u32 vt = mem::r32(player);
    if (vt < kMinValidGuestPtr || !mem::range_mapped(vt + kGameObjectVtblIsAliveSlot, 4)) return;
    const u32 fn_is_alive = mem::r32(vt + kGameObjectVtblIsAliveSlot);
    if (fn_is_alive < kMinValidGuestPtr) return;
    if ((cpu::call(fn_is_alive, {player}) & 0xffu) == 0u) {
        cpu::skip_function(c, 0u);
        return;
    }
    if ((cpu::call(fn_player_is_grappling, {player, 1u}) & 0xffu) != 0u) {
        cpu::skip_function(c, 0u);
        return;
    }
    cpu::skip_function(c, 1u);
}

void on_game_world_update(cpu::Ctx& c) {
    // Freeze world simulation when 5 Minutes to Kill completes (00:00) so enemies, physics,
    // and player controls stop behind the results overlay while rendering and menu fade continue.
    if (results_freeze_active()) {
        cpu::skip_function(c, 0);
    }
}

void on_layer_game_world_update(cpu::Ctx& c) {
    g_layer_game_world = c.reg(0);
}

// A safety net: a run that does not end, or a results page that does not show, is helped along after a while (see
// RunEndWatch). One known way: the game stops fading the page in while it takes itself to be paused, so a pause that
// falls into that half second leaves the page all but transparent for good.
void watch_run_end(u32 player) {
    const u32 now = SDL_GetTicks();
    const int dt = g_run_end_last_ticks != 0 ? int(now - g_run_end_last_ticks) : 0;
    g_run_end_last_ticks = now;

    const u32 layer = g_layer_game_world;
    if (layer < kMinValidGuestPtr || !fn_gw_state_transition || !fn_wh_set_alpha || !fn_hud_is_paused ||
        !mem::range_mapped(layer, kGameWorldFogOffset + 4)) return;
    const u32 state = mem::r32(layer + kGameWorldStateOffset);
    const u32 hud = layer + kGameWorldHudOffset;
    const bool paused = (cpu::call(fn_hud_is_paused, {hud}) & 0xffu) != 0u;

    const bool run_ended = g_results_freeze.load(std::memory_order_relaxed);
    const bool playing = state == static_cast<u32>(GameWorldState::Playing);
    const bool fading = state == static_cast<u32>(GameWorldState::EndScreenFadeIn);
    const bool on_page = state == static_cast<u32>(GameWorldState::SurvivalResults);
    const bool dead = !run_ended && playing && player >= kMinValidGuestPtr &&
                      (guest::vcall(player, kGameObjectVtblIsAliveSlot) & 0xffu) == 0u;
    if (dead && paused) return;  // the pause menu was opened while falling: the run goes on when it is closed

    const u32 layout = mem::r32(layer + kGameWorldEndScreenOffset + kWidgetHandlerLayoutOffset);
    const float shown = on_page && layout >= kMinValidGuestPtr && mem::range_mapped(layout + kLayoutAlphaOffset, 4)
                            ? objs::rf(layout + kLayoutAlphaOffset) : 0.0f;
    // (any other state: the player has already left the page)
    const bool page_visible = run_ended && !fading && (!on_page || shown >= 0.99f);

    const int dead_ms = g_run_end.dead_ms();
    if (run_ended && g_run_end.page_ms() == 0 && dead_ms > 0) {
        LOGD("[survival] the run ended %d ms after the player's death", dead_ms);
    }
    if (!run_ended) g_run_end_page_forced = false;
    const bool long_death = dead && mem::r32(player + kPlayerDeathMethodOffset) == kDeathMethodLong;
    const auto step = g_run_end.tick(dt, dead, run_ended, page_visible, long_death);
    if (step == survival_core::RunEndWatch::Step::EndRun) {
        LOGW("[survival] the run did not end %.1f s after the player's death (player state=%d, HUD state=%d): ending it",
             double(dead_ms + dt) / 1000.0, int(mem::r32(player + kPlayerStateOffset)),
             int(mem::r32(hud + kHudStateOffset)));
        cpu::call(fn_gw_state_transition, {layer, static_cast<u32>(GameWorldState::EndScreenFadeIn)});
        return;
    }
    if (step != survival_core::RunEndWatch::Step::ShowPage) return;

    const u32 fog = mem::r32(layer + kGameWorldFogOffset);
    const bool fog_ok = fog >= kMinValidGuestPtr && mem::range_mapped(fog + kFogAlphaOffset, 4);
    if (!std::exchange(g_run_end_page_forced, true)) {
        LOGW("[survival] the results page was not visible %.1f s after the run ended: showing it "
             "(screen state=%u, background=%.2f, page fade=%.2f shown=%.2f, HUD state=%u paused=%d, layer fade=%u)",
             double(g_run_end.page_ms()) / 1000.0, state, fog_ok ? double(objs::rf(fog + kFogAlphaOffset)) : -1.0,
             double(objs::rf(layer + kGameWorldEndScreenFadeOffset)), double(shown), mem::r32(hud + kHudStateOffset),
             paused ? 1 : 0, mem::r32(layer + kGameWorldLayerFadeOffset));
    }
    constexpr u32 kOne = 0x3f800000u;  // 1.0f
    if (fading) {
        if (fog_ok) mem::w32(fog + kFogAlphaOffset, kOne);  // the game opens the page once this is full
    } else {
        mem::w32(layer + kGameWorldEndScreenFadeOffset, kOne);
        cpu::call(fn_wh_set_alpha, {layer + kGameWorldEndScreenOffset, kOne});
    }
}

void tick_results_page() {
    const u32 now = SDL_GetTicks();
    const int ms = int(std::min(now - std::exchange(g_results_last_ticks, now), 100u));
    const u32 layer = g_layer_game_world;
    const u32 state = layer >= kMinValidGuestPtr && mem::range_mapped(layer + kGameWorldStateOffset, 4)
                          ? mem::r32(layer + kGameWorldStateOffset) : 0u;
    if (state != static_cast<u32>(GameWorldState::SurvivalResults)) {
        if (state != static_cast<u32>(GameWorldState::EndScreenFadeIn)) g_results_count.stop();  // the page is left
        survival_sounds::counting(false);
        g_results_skip.store(false, std::memory_order_relaxed);  // still shooting
        return;
    }
    const auto show = [](const auto& line) { set_layout_mutable_text(g_results_layout, line.entity, line.text); };
    const bool skip = g_results_skip.exchange(false, std::memory_order_relaxed);
    if (skip ? g_results_count.finish(show) : g_results_count.tick(ms, show)) survival_sounds::play(survival_sounds::Sound::credits);
    survival_sounds::counting(g_results_count.counting());
}

void on_chase_can_use_direct_path(cpu::Ctx& c) {
    // In Survival Mode, allow direct chase up/down walkable ramps (up to 6 m, <= 0.65 slope)
    // AND verify continuous walkable ground along the line via GameWorld::getGroundPoint so
    // enemies across an open chasm with open railings (e.g. Miner Threat parallel walkways)
    // reject direct chase and route cleanly around railings via PathFinder instead.
    if (!g_active.load(std::memory_order_relaxed)) return;
    if (!fn_action_get_owner || !fn_action_get_player || !fn_obj_ai_can_see_swept || !fn_obj_get_up) return;

    const u32 action = c.reg(0);
    const u32 owner = cpu::call(fn_action_get_owner, {action});
    const u32 player = cpu::call(fn_action_get_player, {action});
    if (owner < kMinValidGuestPtr || player < kMinValidGuestPtr) return;

    if ((cpu::call(fn_obj_ai_can_see_swept, {owner, player, kAiCanSeeSweptMask}) & 0xffu) == 0u) {
        cpu::skip_function(c, 0u);
        return;
    }
    objs::Vec3 up_owner{}, up_player{}, pos_owner{}, pos_player{};
    if (!read_guest_obj_up(owner, up_owner) || !read_guest_obj_up(player, up_player) ||
        !read_guest_obj_pos(owner, pos_owner) || !read_guest_obj_pos(player, pos_player)) {
        return;
    }
    const float up_dot = up_owner.x * up_player.x + up_owner.y * up_player.y + up_owner.z * up_player.z;
    const float dx = pos_player.x - pos_owner.x;
    const float dy = pos_player.y - pos_owner.y;
    const float dz = pos_player.z - pos_owner.z;
    const float vert_delta = dx * up_owner.x + dy * up_owner.y + dz * up_owner.z;
    const float total_sq = dx * dx + dy * dy + dz * dz;
    const float horiz_dist = std::sqrt(std::max(0.0f, total_sq - vert_delta * vert_delta));
    if (!survival_core::should_allow_direct_chase(horiz_dist, vert_delta, up_dot)) {
        cpu::skip_function(c, 0u);
        return;
    }

    if (horiz_dist > kDirectGroundCheckMinHoriz && mem::range_mapped(owner + kGameObjectWorldOffset, 4)) {
        const u32 world = mem::r32(owner + kGameObjectWorldOffset);
        if (!has_continuous_walkable_ground(world, pos_owner, pos_player, up_owner)) {
            cpu::skip_function(c, 0u);
            return;
        }
    }
    cpu::skip_function(c, 1u);
}

void on_obj_ai_can_see_swept(cpu::Ctx& c) {
    // In Survival Mode, cap ActionWander at ~2.5 s so Brutes (after a failed CHARGE) and other
    // ground enemies briefly clear obstacles and then cleanly complete WANDER to retry CHASE_PLAYER
    // via the pathfinding graph instead of wandering away indefinitely out of swept LOS.
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 lr = c.lr();
    if (lr != g_wander_los_ret1 && lr != g_wander_los_ret2) return;
    const u32 owner = c.reg(0);
    if (owner < kMinValidGuestPtr) return;
    bool retry = false;
    {
        std::lock_guard lk(g_mu);
        retry = g_wander_retry.should_retry(owner, g_sched.elapsed_ms());
    }
    if (retry) {
        cpu::skip_function(c, 1u);
    }
}

void on_obj_ai_can_see2(cpu::Ctx& c) {
    // Prevent PathFollowingComponent2::followPath() from cutting corners across open chasms
    // or pits through open railings when its 2 m lookahead target passes visibility.
    if (!g_active.load(std::memory_order_relaxed)) return;
    if (c.lr() != g_follow_path_can_see2_ret) return;
    const u32 owner = c.reg(0);
    const u32 target_ptr = c.reg(1);
    if (owner < kMinValidGuestPtr || target_ptr < kMinValidGuestPtr ||
        !mem::range_mapped(owner + kGameObjectWorldOffset, 4) || !mem::range_mapped(target_ptr, 12)) {
        return;
    }
    if (mem::range_mapped(owner + kGameObjectTypeOffset, 4)) {
        const auto kind = static_cast<survival_core::EnemyKind>(mem::r32(owner + kGameObjectTypeOffset));
        if (survival_core::is_lurker_enemy(kind)) return;
    }
    objs::Vec3 owner_pos{}, owner_up{};
    if (!read_guest_obj_pos(owner, owner_pos) || !read_guest_obj_up(owner, owner_up)) return;
    const objs::Vec3 target_pos = {objs::rf(target_ptr), objs::rf(target_ptr + 4), objs::rf(target_ptr + 8)};
    if (!std::isfinite(target_pos.x) || !std::isfinite(target_pos.y) || !std::isfinite(target_pos.z)) return;
    const u32 world = mem::r32(owner + kGameObjectWorldOffset);
    if (!has_continuous_walkable_ground(world, owner_pos, target_pos, owner_up)) {
        cpu::skip_function(c, 0u);
    }
}

void on_charge_update_end(cpu::Ctx& c) {
    // At the epilogue of ActionCharge::update (r4 = the action); see should_keep_charge_solid.
    if (!g_active.load(std::memory_order_relaxed) || !fn_action_get_owner || !fn_obj_set_immovable) return;
    const u32 owner = cpu::call(fn_action_get_owner, {c.reg(4)});
    if (owner < kMinValidGuestPtr || !mem::range_mapped(owner + kGameObjectFlagsOffset, 4)) return;
    if (survival_core::should_keep_charge_solid(true, mem::r32(owner + kGameObjectFlagsOffset))) {
        cpu::call(fn_obj_set_immovable, {owner, 0u});
    }
}

void on_pathfinder_find_node(cpu::Ctx& c) {
    // iPad Survival scenes place PathNode actors at the scene root ("/dspathnode_38"), but
    // Android's MapData basename helper only strips '/' when index > 0, leaving a leading '/'.
    // Normalize the lookup name here during Survival Mode so GameWorld::buildPathFindingNetwork()
    // links all authored PathConnection edges across all 4 Survival arenas.
    if (!g_active.load(std::memory_order_relaxed)) return;
    const u32 pf = c.reg(0);
    const u32 name_ws = c.reg(1);
    if (pf < kMinValidGuestPtr || name_ws < kMinValidGuestPtr || !mem::range_mapped(pf, 4)) return;
    const std::string raw = read_guest_wstring(name_ws);
    const std::string_view norm = survival_core::normalize_path_node_lookup_name(raw);
    if (norm.size() == raw.size()) return;  // no leading slash; let native findNode handle it

    u32 cur = mem::r32(pf);
    for (std::size_t guard = 0; cur != pf && guard < kMaxPathNodesScan; ++guard) {
        if (cur < kMinValidGuestPtr || !mem::range_mapped(cur, kPathListNodeMinReadSize)) break;
        const u32 node_addr = mem::r32(cur + kPathListNodeValueOffset);
        cur = mem::r32(cur);
        if (node_addr < kMinValidGuestPtr || !mem::range_mapped(node_addr + kPathNodeNameOffset, 12)) continue;
        if (read_guest_wstring(node_addr + kPathNodeNameOffset) == norm) {
            cpu::skip_function(c, node_addr);
            return;
        }
    }
    cpu::skip_function(c, 0u);
}

void on_pathfinder_find_shortest_path(cpu::Ctx& c) {
    // In Survival Mode, prevent Miner Threat's disconnected +3 m Lurker ceiling-copy path layer
    // from trapping ground Necromorphs on the wrong component, and add a ramp-crest fallback +
    // runner-up A* pair retry so enemies on slopes never drop into startIdle(1000).
    if (!g_active.load(std::memory_order_relaxed)) return;
    if (!fn_pathnode_can_connect || !fn_obj_ai_can_see_node || !fn_pathfinder_astar || !fn_obj_get_up) return;

    const u32 pf = c.reg(0);
    const u32 from_obj = c.reg(1);
    const u32 to_obj = c.reg(2);
    const u32 out_path = c.reg(3);
    if (pf < kMinValidGuestPtr || from_obj < kMinValidGuestPtr || to_obj < kMinValidGuestPtr ||
        out_path < kMinValidGuestPtr || !mem::range_mapped(pf, 4) || !mem::range_mapped(from_obj, 4)) {
        return;
    }

    const u32 from_vt = mem::r32(from_obj);
    if (from_vt < kMinValidGuestPtr || !mem::range_mapped(from_vt + kGameObjectVtblGetPathConnTypeSlot, 4)) return;
    const u32 fn_get_conn_type = mem::r32(from_vt + kGameObjectVtblGetPathConnTypeSlot);
    if (fn_get_conn_type < kMinValidGuestPtr) return;
    const u32 conn_type = cpu::call(fn_get_conn_type, {from_obj});

    objs::Vec3 from_pos{}, to_pos{}, from_up{}, to_up{};
    if (!read_guest_obj_pos(from_obj, from_pos) || !read_guest_obj_pos(to_obj, to_pos) ||
        !read_guest_obj_up(from_obj, from_up) || !read_guest_obj_up(to_obj, to_up)) {
        return;
    }

    bool is_lurker = false;
    if (mem::range_mapped(from_obj + kGameObjectTypeOffset, 4)) {
        const auto kind = static_cast<survival_core::EnemyKind>(mem::r32(from_obj + kGameObjectTypeOffset));
        is_lurker = survival_core::is_lurker_enemy(kind);
    }

    struct NodeEntry {
        u32 addr = 0;
        objs::Vec3 pos{};
        objs::Vec3 up{};
    };
    std::vector<NodeEntry> nodes;
    std::vector<survival_core::PathNodePos> node_positions;
    u32 list_cur = mem::r32(pf);
    for (std::size_t guard = 0; list_cur != pf && guard < kMaxPathNodesScan; ++guard) {
        if (list_cur < kMinValidGuestPtr || !mem::range_mapped(list_cur, kPathListNodeMinReadSize)) break;
        const u32 node_addr = mem::r32(list_cur + kPathListNodeValueOffset);
        list_cur = mem::r32(list_cur);
        if (node_addr < kMinValidGuestPtr || !mem::range_mapped(node_addr, kPathNodeMinReadSize)) continue;
        NodeEntry ne;
        ne.addr = node_addr;
        ne.pos = {objs::rf(node_addr + kPathNodePosOffset), objs::rf(node_addr + kPathNodePosOffset + 4),
                  objs::rf(node_addr + kPathNodePosOffset + 8)};
        ne.up = {objs::rf(node_addr + kPathNodeUpOffset), objs::rf(node_addr + kPathNodeUpOffset + 4),
                 objs::rf(node_addr + kPathNodeUpOffset + 8)};
        if (!std::isfinite(ne.pos.x) || !std::isfinite(ne.pos.y) || !std::isfinite(ne.pos.z)) continue;
        nodes.push_back(ne);
        node_positions.push_back({ne.pos.x, ne.pos.y, ne.pos.z});
    }
    if (nodes.empty()) {
        cpu::skip_function(c, 0u);
        return;
    }

    std::unordered_map<u32, std::size_t> node_index;
    node_index.reserve(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) node_index.emplace(nodes[i].addr, i);

    // Collect real PathNode adjacency edges so upper-twin filtering removes the entire
    // disconnected ceiling-copy component (including Miner Threat's un-twinned bridge node).
    std::vector<std::pair<std::size_t, std::size_t>> edges;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const u32 head = nodes[i].addr + kPathNodeConnsListOffset;
        if (!mem::range_mapped(head, 4)) continue;
        u32 cur = mem::r32(head);
        for (std::size_t guard = 0; cur != head && guard < kMaxPathConnsPerNode; ++guard) {
            if (cur < kMinValidGuestPtr || !mem::range_mapped(cur, kPathListNodeMinReadSize)) break;
            const u32 conn = mem::r32(cur + kPathListNodeValueOffset);
            cur = mem::r32(cur);
            if (conn < kMinValidGuestPtr || !mem::range_mapped(conn, 8)) continue;
            const u32 a = mem::r32(conn);
            const u32 b = mem::r32(conn + 4);
            const u32 other = (a == nodes[i].addr) ? b : ((b == nodes[i].addr) ? a : 0u);
            if (!other) continue;
            auto it = node_index.find(other);
            if (it != node_index.end() && it->second > i) {
                edges.push_back({i, it->second});
            }
        }
    }

    const std::vector<bool> upper_twins = survival_core::find_upper_twin_nodes(node_positions, edges);

    const u32 path_world =
        mem::range_mapped(from_obj + kGameObjectWorldOffset, 4) ? mem::r32(from_obj + kGameObjectWorldOffset) : 0u;

    struct RankedNode {
        u32 addr = 0;
        float dist_sq = 0.0f;
        bool visible = false;
    };
    auto collect_candidates = [&](u32 obj, const objs::Vec3& opos, const objs::Vec3& oup) {
        struct EligNode {
            float dist_sq = 0.0f;
            std::size_t idx = 0;
        };
        std::vector<EligNode> eligible;
        eligible.reserve(nodes.size());
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (!is_lurker && upper_twins[i]) continue;
            const auto& n = nodes[i];
            const float up_dot = n.up.x * oup.x + n.up.y * oup.y + n.up.z * oup.z;
            if (up_dot <= kPathNodeMinUpDot) continue;
            if ((cpu::call(fn_pathnode_can_connect, {n.addr, conn_type}) & 0xffu) == 0u) continue;
            const float dx = n.pos.x - opos.x, dy = n.pos.y - opos.y, dz = n.pos.z - opos.z;
            eligible.push_back({dx * dx + dy * dy + dz * dz, i});
        }
        std::sort(eligible.begin(), eligible.end(),
                  [](const EligNode& a, const EligNode& b) { return a.dist_sq < b.dist_sq; });

        std::vector<RankedNode> vis;
        std::vector<RankedNode> nonvis;
        const std::size_t check_n = std::min(eligible.size(), kMaxPathVisChecks);
        for (std::size_t i = 0; i < check_n; ++i) {
            const float dsq = eligible[i].dist_sq;
            const auto& n = nodes[eligible[i].idx];
            const bool can_see =
                (cpu::call(fn_obj_ai_can_see_node, {obj, n.addr, 0u, 0u, kAiCanSeeNodeMask}) & 0xffu) != 0u;
            const bool walkable =
                is_lurker || has_continuous_walkable_ground(path_world, opos, n.pos, oup);
            if (can_see && walkable) {
                vis.push_back({n.addr, dsq, true});
                if (vis.size() >= kMaxPathCandidates) break;
            } else if (walkable && dsq <= kPathFallbackMaxDistSq && nonvis.size() < kMaxPathCandidates) {
                nonvis.push_back({n.addr, dsq, false});
            }
        }
        if (vis.empty() && nonvis.empty()) {
            for (std::size_t i = 0; i < std::min(eligible.size(), kMaxPathCandidates); ++i) {
                nonvis.push_back({nodes[eligible[i].idx].addr, eligible[i].dist_sq, false});
            }
        }
        for (const auto& rn : nonvis) {
            if (vis.size() >= kMaxPathCandidates) break;
            vis.push_back(rn);
        }
        return vis;
    };

    const auto starts = collect_candidates(from_obj, from_pos, from_up);
    // A Lurker on the ceiling can only walk the ceiling, so it heads for the point above the player.
    const bool on_ceiling = is_lurker && survival_core::clings_to_ceiling(from_up.y);
    const auto ends = collect_candidates(to_obj, to_pos, on_ceiling ? from_up : to_up);
    if (starts.empty() || ends.empty()) {
        cpu::skip_function(c, 0u);
        return;
    }

    const float dx_goal = to_pos.x - from_pos.x;
    const float dy_goal = to_pos.y - from_pos.y;
    const float dz_goal = to_pos.z - from_pos.z;
    const float owner_to_goal_sq = dx_goal * dx_goal + dy_goal * dy_goal + dz_goal * dz_goal;

    struct PairCand {
        u32 start = 0;
        u32 end = 0;
        int degenerate_same_node = 0;
        int invis_count = 0;
        float score = 0.0f;
    };
    std::vector<PairCand> pairs;
    pairs.reserve(starts.size() * ends.size());
    for (const auto& s : starts) {
        for (const auto& e : ends) {
            const int degen = (s.addr == e.addr && s.dist_sq < kPathSameNodeNearStartSq &&
                               owner_to_goal_sq > kPathSameNodeMinGoalSq)
                                  ? 1
                                  : 0;
            pairs.push_back(
                {s.addr, e.addr, degen, (s.visible ? 0 : 1) + (e.visible ? 0 : 1), s.dist_sq + e.dist_sq});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const PairCand& a, const PairCand& b) {
        if (a.degenerate_same_node != b.degenerate_same_node) {
            return a.degenerate_same_node < b.degenerate_same_node;
        }
        if (a.invis_count != b.invis_count) return a.invis_count < b.invis_count;
        return a.score < b.score;
    });

    for (const auto& p : pairs) {
        const u32 ok = cpu::call(fn_pathfinder_astar, {pf, p.start, p.end, conn_type, out_path});
        if ((ok & 0xffu) != 0u) {
            cpu::skip_function(c, 1u);
            return;
        }
    }
    cpu::skip_function(c, 0u);
}

void on_gamemode_map_get_mode(cpu::Ctx& c) {
    // The game still has some of the iPad's rules for Survival (world->m_gameMode->getMode() == GameModeType::Survival).
    // Return Survival only for the callers listed in install(), so Android's stripped LayerGameWorld paths stay untouched.
    const bool survival = g_active.load(std::memory_order_relaxed) && g_survival_rules.contains(c.lr());
    c.ret(static_cast<u32>(survival ? GameModeType::Survival : GameModeType::Map));
}

void on_brute_intro_cleanup(cpu::Ctx& c) {
    // ActionIntroSequenceBrute::onAnimEnd unconditionally resets the camera to mode 2 and clears
    // all player freeze flags. In Survival Mode we never locked the camera or froze the player,
    // so skip those calls to avoid yanking the camera out of aiming or breaking active grapples.
    if (g_active.load(std::memory_order_relaxed)) {
        const u32 lr = c.lr();
        if (lr >= g_brute_intro_animend_begin && lr < g_brute_intro_animend_end) {
            cpu::skip_function(c, 0);
        }
    }
}

void write_guest_vec3(u32 addr, const objs::Vec3& v) {
    std::memcpy(mem::ptr<void>(addr), &v.x, 4);
    std::memcpy(mem::ptr<void>(addr + 4), &v.y, 4);
    std::memcpy(mem::ptr<void>(addr + 8), &v.z, 4);
}

// Finds the ceiling around `pos` with the routine that attaches a spawning Lurker to its surface,
// asked from slightly below so the ceiling is met from its underside.
bool find_guest_ceiling(u32 world, const objs::Vec3& pos, objs::Vec3& point, objs::Vec3& normal) {
    if (!fn_world_get_nearest_surface || world < kMinValidGuestPtr) return false;
    static u32 scratch = 0;
    if (!scratch) scratch = mem::data_alloc(48, 16);  // [0..15]=query, [16..31]=surface point, [32..47]=normal
    if (!scratch) return false;
    write_guest_vec3(scratch, {pos.x, pos.y - survival_core::kCeilingProbeBelow, pos.z});
    mem::w32(scratch + 12, 0);
    u32 range = 0;
    std::memcpy(&range, &survival_core::kCeilingProbeRange, 4);
    if ((cpu::call(fn_world_get_nearest_surface, {world, scratch, scratch + 16, scratch + 32, range}) & 0xffu) == 0u) {
        return false;
    }
    point = {objs::rf(scratch + 16), objs::rf(scratch + 20), objs::rf(scratch + 24)};
    normal = {objs::rf(scratch + 32), objs::rf(scratch + 36), objs::rf(scratch + 40)};
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) &&
           survival_core::clings_to_ceiling(normal.y);
}

void on_decide_lurker_resume(cpu::Ctx& c) {
    // See survival_core::is_embedded_in_ceiling: lower the Lurker before it looks for a path.
    if (!g_active.load(std::memory_order_relaxed) || !fn_action_get_owner) return;
    const u32 owner = cpu::call(fn_action_get_owner, {c.reg(0)});
    objs::Vec3 pos{}, up{}, point{}, normal{};
    if (!read_guest_obj_pos(owner, pos) || !read_guest_obj_up(owner, up) ||
        !survival_core::clings_to_ceiling(up.y) || !mem::range_mapped(owner + kGameObjectTransformOffset, 4)) {
        return;
    }
    if (!find_guest_ceiling(mem::r32(owner + kGameObjectWorldOffset), pos, point, normal) ||
        !survival_core::is_embedded_in_ceiling(pos.y, point.y)) {
        return;
    }
    const u32 transform = mem::r32(owner + kGameObjectTransformOffset);
    if (transform < kMinValidGuestPtr || !mem::range_mapped(transform + kTransformOriginOffset, 12)) return;
    write_guest_vec3(transform + kTransformOriginOffset,
                     {pos.x, point.y - survival_core::kLurkerRestGap, pos.z});
}

// Turns Miner Threat's upper path layer into the ceiling path it was meant to be (see
// survival_core::clings_to_ceiling).
void mark_ceiling_path_layer(u32 world) {
    if (!fn_path_conn_get_type || !fn_world_get_nearest_surface) return;
    const u32 pf = world + kGameWorldPathFinderOffset;
    if (!mem::range_mapped(pf, 4)) return;
    std::vector<u32> nodes;
    std::vector<survival_core::PathNodePos> positions;
    std::unordered_map<u32, std::size_t> index;
    u32 cur = mem::r32(pf);
    for (std::size_t guard = 0; cur != pf && guard < kMaxPathNodesScan; ++guard) {
        if (cur < kMinValidGuestPtr || !mem::range_mapped(cur, kPathListNodeMinReadSize)) break;
        const u32 node = mem::r32(cur + kPathListNodeValueOffset);
        cur = mem::r32(cur);
        if (node < kMinValidGuestPtr || !mem::range_mapped(node, kPathNodeMinReadSize)) continue;
        index.emplace(node, nodes.size());
        nodes.push_back(node);
        positions.push_back({objs::rf(node + kPathNodePosOffset), objs::rf(node + kPathNodePosOffset + 4),
                             objs::rf(node + kPathNodePosOffset + 8)});
    }
    std::vector<std::pair<std::size_t, std::size_t>> edges;
    std::vector<u32> conns;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const u32 head = nodes[i] + kPathNodeConnsListOffset;
        u32 it = mem::r32(head);
        for (std::size_t guard = 0; it != head && guard < kMaxPathConnsPerNode; ++guard) {
            if (it < kMinValidGuestPtr || !mem::range_mapped(it, kPathListNodeMinReadSize)) break;
            const u32 conn = mem::r32(it + kPathListNodeValueOffset);
            it = mem::r32(it);
            if (conn < kMinValidGuestPtr || !mem::range_mapped(conn, kPathConnTypeOffset + 4)) continue;
            const auto other = index.find(mem::r32(conn + 4));
            if (mem::r32(conn) != nodes[i] || other == index.end()) continue;
            edges.push_back({i, other->second});
            conns.push_back(conn);
        }
    }
    const std::vector<bool> upper = survival_core::find_upper_twin_nodes(positions, edges);
    std::vector<std::size_t> layer;
    std::size_t confirmed = 0;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (!upper[i]) continue;
        if (survival_core::clings_to_ceiling(objs::rf(nodes[i] + kPathNodeUpOffset + 4))) return;  // already done
        layer.push_back(i);
        objs::Vec3 point{}, normal{};
        if (find_guest_ceiling(world, {positions[i].x, positions[i].y, positions[i].z}, point, normal)) ++confirmed;
    }
    if (!survival_core::is_ceiling_layer(confirmed, layer.size())) return;
    for (const std::size_t i : layer) {
        const u32 pos = nodes[i] + kPathNodePosOffset;
        const u32 up = nodes[i] + kPathNodeUpOffset;
        const auto flipped = survival_core::mirror_node_through_surface(
            positions[i], {objs::rf(up), objs::rf(up + 4), objs::rf(up + 8)});
        mem::w32(nodes[i], kPathNodeTypeWall);
        write_guest_vec3(pos, {flipped.pos.x, flipped.pos.y, flipped.pos.z});
        write_guest_vec3(up, {flipped.up.x, flipped.up.y, flipped.up.z});
    }
    for (const u32 conn : conns) {
        mem::w32(conn + kPathConnTypeOffset, cpu::call(fn_path_conn_get_type, {mem::r32(conn), mem::r32(conn + 4)}));
    }
    LOGI("[survival] turned %zu upper path nodes into a ceiling path for Lurkers", layer.size());
}

void bind_spawn_zones_locked(u32 world) {
    g_bound_world = world;
    g_zones_bound = true;
    const auto& zones = g_sched.plan().zones;
    g_zone_addrs.assign(zones.size(), 0);
    if (!world) return;

    // Map actor_name -> GameObjectSpawnZone* directly from GameWorld::m_objects without
    // calling getObjectByActorName (which returns an sret shared_ptr that would leak refcounts).
    // Layout verified in GameWorld::getObjectByActorName: obj+0x2c -> ActorData*, +0x0c/+0x10 -> wstring begin/end.
    std::unordered_map<std::string, u32> by_actor;
    for (u32 obj : objs::world_objects(world)) {
        if (obj < kMinValidGuestPtr || !mem::range_mapped(obj, kSpawnZoneSurvivalFlagOffset + 1)) continue;
        if (vtbl_spawnzone && mem::r32(obj) != vtbl_spawnzone) continue;
        const u32 actor_data = mem::r32(obj + kGameObjectActorDataOffset);
        if (actor_data < kMinValidGuestPtr || !mem::range_mapped(actor_data, kActorDataMinReadSize)) continue;
        const u32 p = mem::r32(actor_data + kActorDataNameBeginOffset);
        const u32 e = mem::r32(actor_data + kActorDataNameEndOffset);
        if (!p || e <= p || (e - p) > kActorNameMaxBytes || !mem::range_mapped(p, e - p)) continue;
        std::string name;
        name.reserve((e - p) / 2);
        for (u32 q = p; q < e; q += 2) name += char(mem::r16(q));
        if (!name.empty()) by_actor.emplace(std::move(name), obj);
    }

    int bound = 0;
    for (std::size_t i = 0; i < zones.size(); ++i) {
        auto it = by_actor.find(zones[i].actor_name);
        if (it != by_actor.end()) {
            const u32 addr = it->second;
            g_zone_addrs[i] = addr;
            // Mark spawn zone infinitely reusable so endSpawning() resets state to 0 instead of destroying it.
            mem::w8(addr + kSpawnZoneReusableOffset, 1);
            mem::w8(addr + kSpawnZoneSurvivalFlagOffset, 1);
            ++bound;
        }
    }
    int path_nodes = 0;
    int path_conn_half = 0;
    const u32 pf = world + kGameWorldPathFinderOffset;
    if (mem::range_mapped(pf, 4)) {
        u32 cur = mem::r32(pf);
        for (std::size_t guard = 0; cur != pf && guard < kMaxPathNodesScan; ++guard) {
            if (cur < kMinValidGuestPtr || !mem::range_mapped(cur, kPathListNodeMinReadSize)) break;
            const u32 node_addr = mem::r32(cur + kPathListNodeValueOffset);
            cur = mem::r32(cur);
            if (node_addr < kMinValidGuestPtr || !mem::range_mapped(node_addr + kPathNodeConnsListOffset, 4)) continue;
            ++path_nodes;
            const u32 head = node_addr + kPathNodeConnsListOffset;
            u32 cc = mem::r32(head);
            for (std::size_t cg = 0; cc != head && cg < kMaxPathConnsPerNode; ++cg) {
                if (cc < kMinValidGuestPtr || !mem::range_mapped(cc, kPathListNodeMinReadSize)) break;
                cc = mem::r32(cc);
                ++path_conn_half;
            }
        }
    }
    LOGI("[survival] bound %d/%zu native GameObjectSpawnZone instances (%zu waves, %d path nodes, %d path edges)",
         bound, zones.size(), g_sched.plan().waves.size(), path_nodes, path_conn_half / 2);
    mark_ceiling_path_layer(world);
}

// Matches EA's iPad GameObjectPlayable::FromSerialized Survival starter logic:
// preserves any weapons/upgrades/ammo already carried over from the selected profile,
// fills in only missing essentials (Plasma Cutter + 1 full clip + 1 spare clip, Plasma Saw,
// Stasis), ensures a valid equipped weapon, and refills Health & Stasis to max. Kinesis is our
// addition: the iPad does not grant it, so there an empty slot plays without it.
// True if the Plasma Cutter was not there before.
bool apply_starter_kit(u32 player) {
    if (player < kMinValidGuestPtr) return false;
    bool granted_cutter = false;

    if (mem::range_mapped(player + kPlayerPlasmaCutterOffset, 4)) {
        const u32 cutter = mem::r32(player + kPlayerPlasmaCutterOffset);
        if (cutter >= kMinValidGuestPtr && mem::range_mapped(cutter + kWeaponOwnedOffset, 1) &&
            (mem::r8(cutter + kWeaponOwnedOffset) == 0 || !g_used_profile_loadout)) {
            mem::w8(cutter + kWeaponOwnedOffset, 1);
            granted_cutter = true;
            u32 clip_size = 0;
            if (mem::range_mapped(cutter, 4)) {
                const u32 vt = mem::r32(cutter);
                if (vt >= kMinValidGuestPtr && mem::range_mapped(vt + kWeaponVtblGetClipSizeSlot, 4)) {
                    const u32 fn_get_clip_size = mem::r32(vt + kWeaponVtblGetClipSizeSlot);
                    const u32 fn_set_clip = mem::r32(vt + kWeaponVtblSetClipSlot);
                    if (fn_get_clip_size >= kMinValidGuestPtr) {
                        clip_size = cpu::call(fn_get_clip_size, {cutter});
                    }
                    if (clip_size > 0 && fn_set_clip >= kMinValidGuestPtr) {
                        cpu::call(fn_set_clip, {cutter, clip_size});
                    }
                }
            }
            if (fn_weapon_set_ammo_display) {
                cpu::call(fn_weapon_set_ammo_display, {cutter});
            }
            if (clip_size > 0 && fn_item_ctor && fn_inventory_add_item &&
                mem::range_mapped(player + kPlayerInventoryOffset, 4)) {
                const u32 inv = mem::r32(player + kPlayerInventoryOffset);
                if (inv >= kMinValidGuestPtr) {
                    static u32 item_buf = 0;
                    if (!item_buf) item_buf = mem::data_alloc(kItemStructSize, 4);
                    for (u32 off = 0; off < kItemStructSize; off += 4) mem::w32(item_buf + off, 0);
                    cpu::call(fn_item_ctor,
                              {item_buf, static_cast<u32>(ItemType::PlasmaCutterAmmo), clip_size});
                    cpu::call(fn_inventory_add_item, {inv, item_buf, player});
                }
            }
        }
    }

    if (mem::range_mapped(player + kPlayerStasisSlotOffset, 4)) {
        const u32 slot = mem::r32(player + kPlayerStasisSlotOffset);
        if (slot >= kMinValidGuestPtr && mem::range_mapped(slot + kWeaponOwnedOffset, 1) &&
            mem::r8(slot + kWeaponOwnedOffset) == 0) {
            mem::w8(slot + kWeaponOwnedOffset, 1);
        }
    }
    if (mem::range_mapped(player + kPlayerPlasmaSawFlagOffset, 1) &&
        mem::r8(player + kPlayerPlasmaSawFlagOffset) == 0) {
        mem::w8(player + kPlayerPlasmaSawFlagOffset, 1);
    }
    if (mem::range_mapped(player + kPlayerKinesisFlagOffset, 1) &&
        mem::r8(player + kPlayerKinesisFlagOffset) == 0) {
        mem::w8(player + kPlayerKinesisFlagOffset, 1);
    }
    if (mem::range_mapped(player + kPlayerStasisOffset, 4)) {
        const u32 stasis = mem::r32(player + kPlayerStasisOffset);
        if (stasis >= kMinValidGuestPtr && mem::range_mapped(stasis + kWeaponOwnedOffset, 1) &&
            mem::r8(stasis + kWeaponOwnedOffset) == 0) {
            mem::w8(stasis + kWeaponOwnedOffset, 1);
        }
    }

    // Equip Plasma Cutter if the current weapon slot is invalid or unowned.
    if (fn_player_set_current_weapon && mem::range_mapped(player + kPlayerCurrentWeaponOffset, 4)) {
        const u32 cur_idx = mem::r32(player + kPlayerCurrentWeaponOffset);
        bool valid_cur = false;
        if (cur_idx <= kMaxWeaponIndex && mem::range_mapped(player + kPlayerWeaponsBaseOffset + cur_idx * 4u, 4)) {
            const u32 cur_wpn = mem::r32(player + kPlayerWeaponsBaseOffset + cur_idx * 4u);
            if (cur_wpn >= kMinValidGuestPtr && mem::range_mapped(cur_wpn + kWeaponOwnedOffset, 1) &&
                mem::r8(cur_wpn + kWeaponOwnedOffset) != 0) {
                valid_cur = true;
            }
        }
        if (!valid_cur) {
            cpu::call(fn_player_set_current_weapon, {player, kWeaponIndexPlasmaCutter});
        }
    }

    if (fn_player_get_health_max && fn_player_set_health) {
        const u32 max_hp = cpu::call(fn_player_get_health_max, {player});
        cpu::call(fn_player_set_health, {player, max_hp, 0});
        if (fn_signal_filter_set_steady && mem::range_mapped(player + kPlayerHealthOffset, 4)) {
            cpu::call(fn_signal_filter_set_steady,
                      {player + kPlayerHealthFilterOffset, mem::r32(player + kPlayerHealthOffset)});
        }
    }
    if (fn_player_get_stasis_max && fn_player_set_stasis) {
        const u32 max_stasis = cpu::call(fn_player_get_stasis_max, {player});
        cpu::call(fn_player_set_stasis, {player, max_stasis});
    }

    return granted_cutter;
}

// --map: a new game has nothing yet, as the first level hands it out along the way. A map of one's own may not, so the player
// gets the same as in an empty Survival slot. A checkpoint has it already.
void equip_for_map(u32 player) {
    if (!custom_map::active() || is_non_story_session() || patches::current_level() != custom_map::kStandsInFor ||
        !mem::range_mapped(player + kPlayerWeaponsBaseOffset, 4 * 4))
        return;
    for (u32 i = 0; i < 4; ++i) {  // Plasma Cutter, Ripper, Line Gun, Corer
        const u32 gun = mem::r32(player + kPlayerWeaponsBaseOffset + i * 4u);
        if (gun < kMinValidGuestPtr || !mem::range_mapped(gun + kWeaponOwnedOffset, 1) || mem::r8(gun + kWeaponOwnedOffset) != 0) return;
    }
    apply_starter_kit(player);
    LOGI("--map: the player has the Survival starter kit");
}

// Starts a level with no profile to carry over, on fresh in-memory save data (disk writes stay suppressed).
// These are the steps of Application::loadLevelCheated without its cheat_game flag, which makes
// GameWorld::restartLevel grant every weapon, credits and power nodes and so unlocks achievements.
// EA's iPad Application::StartSurvival() likewise clears that flag and calls the normal LoadLevel().
void load_level_without_profile(const std::string& level_id) {
    if (!fn_settings_inst || !fn_settings_get_profile || !fn_settings_get_profile_index ||
        !fn_settings_set_profile_index || !fn_save_mark_game_start) {
        LOGW("[survival] cannot load %s without a profile: save functions unavailable", level_id.c_str());
        return;
    }
    const u32 settings = cpu::call(fn_settings_inst, {});
    int slot = int(cpu::call(fn_settings_get_profile_index, {settings}));
    if (slot < 0 || slot >= kProfileSlotCount) {
        slot = 0;
        cpu::call(fn_settings_set_profile_index, {settings, 0u});
    }
    const u32 sp_ptr = cpu::call(fn_settings_get_profile, {settings, u32(slot)});
    if (sp_ptr < kMinValidGuestPtr || !mem::range_mapped(sp_ptr, 4)) return;
    const u32 save = mem::r32(sp_ptr);
    if (save < kMinValidGuestPtr || !mem::range_mapped(save + kSaveGameCheatGameOffset, 1)) return;

    const u32 level = guest::wstring(level_id);
    mem::w8(save + kSaveGameCheatGameOffset, 0);
    cpu::call(fn_save_mark_game_start, {save, level, 0u});
    cpu::call(fn_load_level, {cpu::call(fn_app_inst, {}), level, 0u});
}

void trigger_level_load_now(int arena_num, survival_core::Mode mode) {
    const auto* arena = survival_core::find_arena_by_number(arena_num);
    if (!arena || !arena_available(arena_num)) return;
    if (!fn_app_inst || !fn_load_level) {
        LOGW("[survival] cannot load %s: Application level loader unavailable", arena->level_id);
        return;
    }
    {
        std::lock_guard lk(g_mu);
        g_next_launch_mode = mode;
        g_pending_chapter_level.clear();
        g_active_chapter_level.clear();
    }
    g_results_freeze.store(false, std::memory_order_relaxed);
    g_layer_game_world = 0;
    g_chapter_replay_active.store(false, std::memory_order_relaxed);
    g_pending_chapter_replay.store(false, std::memory_order_relaxed);
    g_pending_survival.store(true, std::memory_order_relaxed);

    // From the main menu, the slot selected there. With /survival_N none may be: forget the one played before.
    if (g_main_menu >= kMinValidGuestPtr && mem::range_mapped(g_main_menu + kMainMenuSelectedProfileOffset, 4)) {
        const int selected = int(mem::r32(g_main_menu + kMainMenuSelectedProfileOffset));
        g_selected_profile_slot = selected >= 0 && selected < kProfileSlotCount ? selected : kNoProfileSelected;
    }
    int slot = kNoProfileSelected;
    if (prepare_profile_carryover(&slot)) {
        {
            std::lock_guard lk(g_mu);
            g_used_profile_loadout = true;
        }
        LOGI("[survival] launching arena %d (%s / %s, mode=%s, profile=%d carryover=1)", arena->number, arena->title,
             arena->level_id, mode == survival_core::Mode::Timed ? "timed" : "endless", slot);
        cpu::call(fn_load_level, {cpu::call(fn_app_inst, {}), guest::wstring(arena->level_id), 0u});
        return;
    }

    {
        std::lock_guard lk(g_mu);
        g_used_profile_loadout = false;
    }
    LOGI("[survival] launching arena %d (%s / %s, mode=%s, empty slot, starter kit)", arena->number, arena->title,
         arena->level_id, mode == survival_core::Mode::Timed ? "timed" : "endless");
    load_level_without_profile(arena->level_id);
}

void trigger_chapter_load_now(const std::string& level_id) {
    if (level_id.empty()) return;
    if (!fn_app_inst || !fn_load_level) {
        LOGW("[survival] cannot load chapter %s: Application level loader unavailable", level_id.c_str());
        return;
    }
    {
        std::lock_guard lk(g_mu);
        g_pending_chapter_level = level_id;
    }
    g_results_freeze.store(false, std::memory_order_relaxed);
    g_layer_game_world = 0;
    g_pending_survival.store(false, std::memory_order_relaxed);
    g_active.store(false, std::memory_order_relaxed);
    apply_survival_update_range(false);
    g_pending_chapter_replay.store(true, std::memory_order_relaxed);

    int slot = kNoProfileSelected;
    if (prepare_profile_carryover(&slot)) {
        LOGI("[survival] launching chapter %s via Chapter Select (profile=%d carryover=1, saves suppressed)",
             level_id.c_str(), slot);
        cpu::call(fn_load_level, {cpu::call(fn_app_inst, {}), guest::wstring(level_id), 0u});
        return;
    }

    LOGI("[survival] launching chapter %s via Chapter Select (empty slot, saves suppressed)", level_id.c_str());
    load_level_without_profile(level_id);
}

}  // namespace

void init(const std::string& ios_assets_dir) {
    std::lock_guard lk(g_mu);
    g_ios_assets_dir = ios_assets_dir;
    survival_sounds::init(ios_assets_dir);
    g_arena_present = {};
    g_arena_count = 0;
    g_ipad_level_index_path.clear();
    g_ipad_ui_frontend_path.clear();
    g_ipad_ui_ingame_path.clear();
    g_ipad_checkpoints_path.clear();
    g_patched_level_index.reset();
    g_ipad_ui_frontend.reset();
    g_ipad_ui_ingame.reset();
    g_ipad_checkpoints.reset();
    g_map_cache.clear();
    if (ios_assets_dir.empty()) return;

    std::error_code ec;
    const fs::path li_path = host_file::path(ios_assets_dir) / "published" / "data" / "level_index.sb";
    if (!fs::is_regular_file(li_path, ec)) return;
    g_ipad_level_index_path = host_file::utf8(li_path);

    const fs::path ui_path =
        host_file::path(ios_assets_dir) / "published" / "texturepacks_ui" / "ui_frontend.m3g";
    if (fs::is_regular_file(ui_path, ec)) {
        g_ipad_ui_frontend_path = host_file::utf8(ui_path);
    }
    const fs::path ig_path =
        host_file::path(ios_assets_dir) / "published" / "texturepacks_ui" / "ui_ingame.m3g";
    if (fs::is_regular_file(ig_path, ec)) {
        g_ipad_ui_ingame_path = host_file::utf8(ig_path);
    }
    const fs::path ck_path =
        host_file::path(ios_assets_dir) / "published" / "texturepacks_ui" / "checkpoints.m3g";
    if (fs::is_regular_file(ck_path, ec)) {
        g_ipad_checkpoints_path = host_file::utf8(ck_path);
    }

    for (std::size_t i = 0; i < survival_core::kArenas.size(); ++i) {
        const fs::path mp = host_file::path(ios_assets_dir) / "published" / "maps" / survival_core::kArenas[i].map_file;
        if (fs::is_regular_file(mp, ec)) {
            g_arena_present[i] = true;
            ++g_arena_count;
        }
    }
    if (g_arena_count > 0) {
        LOGI("[survival] %d/4 iPad Survival arenas available (select Save Slot -> Play menu, /survival, --survival 1..4)",
             g_arena_count);
    }
}

void install() {
    fn_spawnzone_spawn = elf::find("_ZN19GameObjectSpawnZone5spawnEv");
    if (u32 v = elf::find("_ZTV19GameObjectSpawnZone")) vtbl_spawnzone = v + 8;
    fn_world_keep_alive = elf::find("_ZN9GameWorld22getSpawnKeepAliveCountEv");
    fn_world_obj_alive = elf::find("_ZN9GameWorld19getObjectAliveCountEN10GameObject4TypeE");
    fn_player_allow_spawns = elf::find("_ZNK18GameObjectPlayable11allowSpawnsEv");
    fn_tweaks_get = elf::find("_ZN6Tweaks3getEv");
    fn_player_get_health_max = elf::find("_ZNK18GameObjectPlayable12getHealthMaxEv");
    fn_player_set_health = elf::find("_ZN18GameObjectPlayable9setHealthEfa");
    fn_player_get_stasis_max = elf::find("_ZNK18GameObjectPlayable12getStasisMaxEv");
    fn_player_set_stasis = elf::find("_ZN18GameObjectPlayable9setStasisEf");
    fn_player_set_current_weapon = elf::find("_ZN18GameObjectPlayable16setCurrentWeaponENS_11WeaponIndexE");
    fn_signal_filter_set_steady = elf::find("_ZN12SignalFilter14setSteadyStateEf");
    fn_weapon_set_ammo_display = elf::find("_ZN6Weapon19setAmmoDisplayCountEv");
    fn_item_ctor = elf::find("_ZN4ItemC1ENS_4TypeEj");
    fn_inventory_add_item = elf::find("_ZN9Inventory7addItemER4ItemPK18GameObjectPlayable");
    fn_app_inst = elf::find("_ZN11Application11getInstanceEv");
    fn_load_level =
        elf::find("_ZN11Application9loadLevelERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEi");
    fn_get_game_alloc = elf::find("_Z19GetAllocatorForGamev");
    fn_entity_get_id = elf::find("_ZN2im6layout6Entity5getIdEv");
    fn_large_btn_ctor = elf::find(
        "_ZN11LargeButtonC1ERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEPNS0_6vectorINS0_10shared_ptrINS2_6layout6EntityENS0_9allocatorENS0_17smart_ptr_deleterISA_EEEESB_EERSE_");
    fn_stretch_btn_ctor = elf::find(
        "_ZN13StretchButtonC1ERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEPNS0_6vectorINS0_10shared_ptrINS2_6layout6EntityENS0_9allocatorENS0_17smart_ptr_deleterISA_EEEESB_EERSE_");
    fn_stretch_btn_set_text =
        elf::find("_ZN13StretchButton7setTextERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    fn_small_btn_ctor = elf::find(
        "_ZN11SmallButtonC1ERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEPNS0_6vectorINS0_10shared_ptrINS2_6layout6EntityENS0_9allocatorENS0_17smart_ptr_deleterISA_EEEESB_EERSE_");
    fn_small_btn_set_icon = elf::find("_ZN11SmallButton7setIconENS_8IconTypeE");
    fn_arrow_btn_ctor = elf::find(
        "_ZN11ArrowButtonC1ERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEPNS0_6vectorINS0_10shared_ptrINS2_6layout6EntityENS0_9allocatorENS0_17smart_ptr_deleterISA_EEEESB_EERSE_");
    fn_bg_fog_ctor = elf::find(
        "_ZN13BackgroundFogC1ERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEPNS0_6vectorINS0_10shared_ptrINS2_6layout6EntityENS0_9allocatorENS0_17smart_ptr_deleterISA_EEEESB_EERSE_");
    fn_sp_widget_default_ctor = elf::find(
        "_ZN5eastl10shared_ptrI12LayoutWidgetNS_9allocatorENS_17smart_ptr_deleterIS1_EEEC1Ev");
    fn_sp_widget_from_large = elf::find(
        "_ZN5eastl10shared_ptrI12LayoutWidgetNS_9allocatorENS_17smart_ptr_deleterIS1_EEEC1I11LargeButtonEEPT_");
    fn_sp_widget_from_stretch = elf::find(
        "_ZN5eastl10shared_ptrI12LayoutWidgetNS_9allocatorENS_17smart_ptr_deleterIS1_EEEC1I13StretchButtonEEPT_");
    fn_sp_widget_from_small = elf::find(
        "_ZN5eastl10shared_ptrI12LayoutWidgetNS_9allocatorENS_17smart_ptr_deleterIS1_EEEC1I11SmallButtonEEPT_");
    fn_sp_fog_dtor = elf::find(
        "_ZN5eastl10shared_ptrI13BackgroundFogNS_9allocatorENS_17smart_ptr_deleterIS1_EEED1Ev");
    fn_sp_entity_dtor = elf::find(
        "_ZN5eastl10shared_ptrIN2im6layout6EntityENS_9allocatorENS_17smart_ptr_deleterIS3_EEED1Ev");
    fn_sp_teximg_dtor = elf::find(
        "_ZN5eastl10shared_ptrIN2im12TextureImageENS_9allocatorENS_17smart_ptr_deleterIS2_EEED1Ev");
    fn_text_mgr_inst = elf::find("_ZN2im11TextManager11getInstanceEv");
    fn_text_mgr_get_cstr = elf::find("_ZN2im11TextManager9getStringEPKc");
    fn_btn_set_selected = elf::find("_ZN12LayoutButton11setSelectedEa");
    fn_btn_set_enabled = elf::find("_ZN12LayoutButton10setEnabledEa");
    fn_btn_get_active_rect = elf::find("_ZN12LayoutButton13getActiveRectEv");
    fn_layout_set_entity_visible = elf::find("_ZN2im6layout6Layout16setEntityVisibleEPKwa");
    fn_layout_set_mutable_text = elf::find(
        "_ZN2im6layout6Layout14setMutableTextEPKwRKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    fn_layout_get_entity = elf::find("_ZN2im6layout6Layout9getEntityEPKw");
    fn_entity_set_anchor_offset = elf::find("_ZN2im6layout6Entity15setAnchorOffsetEff");
    fn_texpack_get_image = elf::find(
        "_ZNK2im11TexturePack8getImageERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE");
    fn_sg_push = elf::find("_ZN2im14SpriteGraphics4pushEv");
    fn_sg_pop = elf::find("_ZN2im14SpriteGraphics3popEv");
    fn_sg_set_blending = elf::find("_ZN2im14SpriteGraphics11setBlendingEi");
    fn_sg_set_color = elf::find("_ZN2im14SpriteGraphics8setColorENS_5ColorE");
    fn_sg_draw_image = elf::find(
        "_ZN2im14SpriteGraphics9drawImageERKN5eastl10shared_ptrINS_12TextureImageENS1_9allocatorENS1_17smart_ptr_deleterIS3_EEEEffff");
    fn_menu_state_transition = elf::find("_ZN13LayerMainMenu15stateTransitionENS_5StateE");
    fn_menu_set_layout_name =
        elf::find("_ZN13LayerMainMenu9setLayoutERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    fn_menu_set_camera_anim =
        elf::find("_ZN13LayerMainMenu18setCameraAnimationERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEa");
    fn_menu_set_layout_title =
        elf::find("_ZN13LayerMainMenu14setLayoutTitleERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE");
    fn_gw_state_transition = elf::find("_ZN14LayerGameWorld15stateTransitionENS_5StateE");
    fn_wh_set_alpha = elf::find("_ZN13WidgetHandler14setAlphaFactorEf");
    fn_hud_is_paused = elf::find("_ZNK3Hud8isPausedEv");
    fn_settings_inst = elf::find("_ZN8Settings11getInstanceEv");
    fn_settings_profile_active = elf::find("_ZN8Settings15isProfileActiveEi");
    fn_settings_get_profile = elf::find("_ZNK8Settings10getProfileEi");
    fn_settings_get_current_profile = elf::find("_ZNK8Settings17getCurrentProfileEv");
    fn_save_get_difficulty = elf::find("_ZNK8SaveGame13getDifficultyEv");
    fn_settings_get_profile_index = elf::find("_ZNK8Settings15getProfileIndexEv");
    fn_settings_set_profile_index = elf::find("_ZN8Settings15setProfileIndexEi");
    fn_save_has_completed = elf::find("_ZNK8SaveGame20hasGameBeenCompletedEv");
    fn_save_get_current_level = elf::find("_ZN8SaveGame17getCurrentLevelIdEv");
    fn_save_mark_game_start =
        elf::find("_ZN8SaveGame13markGameStartERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEa");
    fn_save_load_checkpoint = elf::find("_ZN8SaveGame18loadCheckpointSaveEv");
    fn_save_load_level = elf::find("_ZN8SaveGame13loadLevelSaveEv");
    fn_wstring_dealloc =
        elf::find("_ZN5eastl12basic_stringIwN2im20StringEASTLAllocatorEE14DeallocateSelfEv");
    fn_action_get_owner = elf::find("_ZN2ai6Action8getOwnerEv");
    fn_action_get_player = elf::find("_ZN2ai6Action9getPlayerEv");
    fn_player_is_grappling = elf::find("_ZNK18GameObjectPlayable11isGrapplingEa");
    fn_obj_ai_can_see_swept = elf::find("_ZN10GameObject13aiCanSeeSweptEPKS_s");
    fn_obj_ai_can_see_node = elf::find("_ZNK10GameObject8aiCanSeeEPK8PathNodeafs");
    fn_obj_get_up = elf::find("_ZNK10GameObject5getUpEv");
    fn_world_get_ground_point = elf::find("_ZNK9GameWorld14getGroundPointERK9btVector3S2_ff");
    fn_path_conn_get_type = elf::find("_ZN14PathConnection17getConnectionTypeEP8PathNodeS1_");
    fn_world_get_nearest_surface = elf::find("_ZNK9GameWorld17getNearestSurfaceERK9btVector3RS0_S3_f");
    fn_pathnode_can_connect = elf::find("_ZNK8PathNode12canConnectToEN14PathConnection4TYPEE");
    fn_pathfinder_astar = elf::find(
        "_ZNK10PathFinder16findShortestPathEP8PathNodeS1_N14PathConnection4TYPEERN5eastl4listIS1_NS4_9allocatorEEE");
    fn_behaviour_get_action_name = elf::find("_ZNK2ai9Behaviour20getCurrentActionNameEv");

    const std::pair<const char*, const char*> death_hooks[] = {
        {"_ZN20GameObjectNecromorph18startDeathSequenceEv", "GameObjectNecromorph::startDeathSequence"},
        {"_ZN16GameObjectLurker18startDeathSequenceEv", "GameObjectLurker::startDeathSequence"},
        {"_ZN20GameObjectNecromorph7onDeathEv", "GameObjectNecromorph::onDeath"},
        {"_ZN15GameObjectBrute7onDeathEv", "GameObjectBrute::onDeath"},
        {"_ZN18GameObjectPregnant7onDeathEv", "GameObjectPregnant::onDeath"},
        {"_ZN15GameObjectSwarm9killSwarmEv", "GameObjectSwarm::killSwarm"},
    };
    for (const auto& [sym, label] : death_hooks) {
        if (u32 fn = elf::find(sym)) {
            if (!cpu::hook_entry(fn, label, on_necromorph_death))
                LOGW("[survival] could not hook %s", label);
        }
    }
    if (u32 fn = elf::find("_ZN18GameObjectPlayable22updateAutoHealthRefillEi")) {
        if (!cpu::hook_entry(fn, "GameObjectPlayable::updateAutoHealthRefill", on_health_refill))
            LOGW("[survival] could not hook GameObjectPlayable::updateAutoHealthRefill");
    }
    if (u32 fn = elf::find("_ZN18GameObjectPlayable3dieENS_11DeathMethodE")) {
        if (!cpu::hook_entry(fn, "GameObjectPlayable::die", on_player_die))
            LOGW("[survival] could not hook GameObjectPlayable::die");
    }
    if (u32 fn = elf::find("_ZN15AchievementData25registerLimbDismembermentEi")) {
        if (!cpu::hook_entry(fn, "AchievementData::registerLimbDismemberment", on_limb_dismemberment))
            LOGW("[survival] could not hook AchievementData::registerLimbDismemberment");
    }
    const std::tuple<const char*, const char*, cpu::HleFn> hit_hooks[] = {
        {"_ZN10GameObject10onHitRangeER8HitEvent", "GameObject::onHitRange", on_blast},
        {"_ZN20GameObjectNecromorph16onDamageReceivedER8HitEvent", "GameObjectNecromorph::onDamageReceived",
         on_necromorph_damage},
        {"_ZN18GameObjectExploder16onDamageReceivedER8HitEvent", "GameObjectExploder::onDamageReceived",
         on_exploder_damage},
        {"_ZN19GameObjectExplosive5onHitER8HitEvent", "GameObjectExplosive::onHit", on_explosive_hit},
        {"_ZN10SwarmGroup11removeSwarmEP10GameObject", "SwarmGroup::removeSwarm", on_swarm_removed},
        {"_ZN18GameObjectPlayable22stateTransitionGrappleENS_12GrappleStateE",
         "GameObjectPlayable::stateTransitionGrapple", on_player_grapple_state},
    };
    for (const auto& [sym, label, handler] : hit_hooks) {
        const u32 fn = elf::find(sym);
        if (!fn || !cpu::hook_entry(fn, label, handler)) LOGW("[survival] could not hook %s", label);
    }
    if (u32 fn_can_attack = elf::find("_ZN2ai19ActionDecideSlasher9canAttackEv")) {
        const u32 fn_resume = elf::find(
            "_ZN2ai19ActionDecideSlasher6resumeERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEENS_10Transition4TypeE");
        if (fn_resume) {
            const u32 ret1 = fn_resume + kSlasherResumeChaseCanAttackOff1;
            const u32 ret2 = fn_resume + kSlasherResumeChaseCanAttackOff2;
            if (is_arm_bl_to(ret1 - 4u, fn_can_attack) && is_arm_bl_to(ret2 - 4u, fn_can_attack)) {
                g_slasher_chase_can_attack_ret1 = ret1;
                g_slasher_chase_can_attack_ret2 = ret2;
                if (!cpu::hook_entry(fn_can_attack, "ActionDecideSlasher::canAttack", on_slasher_can_attack))
                    LOGW("[survival] could not hook ActionDecideSlasher::canAttack");
            } else {
                LOGW("[survival] ActionDecideSlasher::resume chase call sites did not match expected bl targets");
            }
        }
    }
    if (u32 fn = elf::find("_ZN9GameWorld6updateEi")) {
        if (!cpu::hook_entry(fn, "GameWorld::update", on_game_world_update))
            LOGW("[survival] could not hook GameWorld::update");
    }
    if (u32 fn = elf::find("_ZN14LayerGameWorld13onUpdateEventERKN2im11UpdateEventE")) {
        if (!cpu::hook_entry(fn, "LayerGameWorld::onUpdateEvent", on_layer_game_world_update))
            LOGW("[survival] could not hook LayerGameWorld::onUpdateEvent");
    }
    if (u32 fn = elf::find("_ZN2ai17ActionChasePlayer16canUseDirectPathEv")) {
        if (!cpu::hook_entry(fn, "ActionChasePlayer::canUseDirectPath", on_chase_can_use_direct_path))
            LOGW("[survival] could not hook ActionChasePlayer::canUseDirectPath");
    }
    if (fn_obj_ai_can_see_swept) {
        if (u32 fn_wander_update = elf::find("_ZN2ai12ActionWander6updateEi")) {
            const u32 ret1 = fn_wander_update + kWanderAiCanSeeSweptRetOff1;
            const u32 ret2 = fn_wander_update + kWanderAiCanSeeSweptRetOff2;
            if (is_arm_bl_to(ret1 - 4u, fn_obj_ai_can_see_swept) &&
                is_arm_bl_to(ret2 - 4u, fn_obj_ai_can_see_swept)) {
                g_wander_los_ret1 = ret1;
                g_wander_los_ret2 = ret2;
                if (!cpu::hook_entry(fn_obj_ai_can_see_swept, "GameObject::aiCanSeeSwept", on_obj_ai_can_see_swept))
                    LOGW("[survival] could not hook GameObject::aiCanSeeSwept");
            } else {
                LOGW("[survival] ActionWander::update aiCanSeeSwept call sites did not match expected bl targets");
            }
        }
    }
    fn_obj_set_immovable = elf::find("_ZN10GameObject12setImmovableEa");
    if (u32 fn_charge = elf::find("_ZN2ai12ActionCharge6updateEi")) {
        const u32 end = fn_charge + kChargeUpdateEndOff;
        if (is_arm_bl_to(end - 4u, fn_obj_set_immovable)) {
            if (!cpu::hook_entry(end, "ActionCharge::update end", on_charge_update_end))
                LOGW("[survival] could not hook the end of ActionCharge::update");
        } else {
            LOGW("[survival] ActionCharge::update setImmovable call site did not match expected bl");
        }
    }
    if (u32 fn_can_see2 = elf::find("_ZNK10GameObject9aiCanSee2ERK9btVector3afs")) {
        if (u32 fn_follow = elf::find("_ZN23PathFollowingComponent210followPathEiffff")) {
            const u32 ret = fn_follow + kFollowPathAiCanSee2RetOff;
            if (is_arm_bl_to(ret - 4u, fn_can_see2)) {
                g_follow_path_can_see2_ret = ret;
                if (!cpu::hook_entry(fn_can_see2, "GameObject::aiCanSee2", on_obj_ai_can_see2))
                    LOGW("[survival] could not hook GameObject::aiCanSee2");
            } else {
                LOGW("[survival] PathFollowingComponent2::followPath aiCanSee2 call site did not match expected bl");
            }
        }
    }
    if (u32 fn = elf::find(
            "_ZNK10PathFinder8findNodeERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE")) {
        if (!cpu::hook_entry(fn, "PathFinder::findNode", on_pathfinder_find_node))
            LOGW("[survival] could not hook PathFinder::findNode");
    }
    if (u32 fn = elf::find(
            "_ZNK10PathFinder16findShortestPathEPK10GameObjectS2_RN5eastl4listIP8PathNodeNS3_9allocatorEEE")) {
        if (!cpu::hook_entry(fn, "PathFinder::findShortestPath", on_pathfinder_find_shortest_path))
            LOGW("[survival] could not hook PathFinder::findShortestPath");
    }
    if (u32 fn = elf::find("_ZN2ai18ActionDecideLurker6resumeERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEENS_"
                           "10Transition4TypeE")) {
        if (!cpu::hook_entry(fn, "ActionDecideLurker::resume", on_decide_lurker_resume))
            LOGW("[survival] ActionDecideLurker::resume could not be hooked");
    }

    // Code that is told of Survival:
    // - ActionIntroSequenceBrute::start/onAnimWindow* do not take over the camera, change the field of view or freeze the
    //   player while the Waterworks Brute jumps down and roars.
    // - GameMode::isMode, which only Hud calls: Restart in the pause menu asks once and starts the arena again, without the
    //   choice of checkpoint or chapter, and Restart and Quit ask with the texts for Survival.
    // - GameObject::pickRandomCreditsPickup finds none: what would have been Credits, which are lost with the run, is
    //   ammo instead.
    // - GameObjectPickup::doSpawnArc: with too many items on the ground, the oldest one goes (see set_item_limit).
    // - ActionDeathSequence::update: a body goes after 2 seconds instead of 10.
    for (const auto& sym : elf::g_game.symbols) {
        if (sym.size == 0) continue;
        if (sym.name == "_ZN8GameMode6isModeENS_12GameModeTypeE.clone.3" ||
            sym.name == "_ZNK10GameObject23pickRandomCreditsPickupEv" ||
            sym.name == "_ZN16GameObjectPickup10doSpawnArcEv" ||
            sym.name == "_ZN2ai19ActionDeathSequence6updateEi" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute5startEv" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute17onAnimWindowStartERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP12AnimPlayer3D" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute15onAnimWindowEndERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP12AnimPlayer3D" ||
            sym.name == "_ZN2ai24ActionIntroSequenceBrute18onAnimWindowUpdateERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP12AnimPlayer3Df") {
            g_survival_rules.add(sym.addr, sym.size);
        } else if (sym.name == "_ZN2ai24ActionIntroSequenceBrute9onAnimEndEP12AnimPlayer3Daa") {
            g_brute_intro_animend_begin = sym.addr;
            g_brute_intro_animend_end = sym.addr + sym.size;
        }
    }
    if (!g_survival_rules.empty()) {
        if (u32 fn = elf::find("_ZNK11GameModeMap7getModeEv")) {
            if (!cpu::replace_function(fn, "GameModeMap::getMode", on_gamemode_map_get_mode))
                LOGW("[survival] could not replace GameModeMap::getMode");
        }
    }
    if (g_brute_intro_animend_begin < g_brute_intro_animend_end) {
        if (u32 fn = elf::find("_ZN16CameraController13setModeInterpENS_4ModeEi")) {
            if (!cpu::hook_entry(fn, "CameraController::setModeInterp", on_brute_intro_cleanup))
                LOGW("[survival] could not hook CameraController::setModeInterp");
        }
        if (u32 fn = elf::find("_ZN18GameObjectPlayable13setFreezeFlagEia")) {
            if (!cpu::hook_entry(fn, "GameObjectPlayable::setFreezeFlag", on_brute_intro_cleanup))
                LOGW("[survival] could not hook GameObjectPlayable::setFreezeFlag");
        }
    }

    // Hook LayerMainMenu and LayoutWidget factory to connect the native 4-button UI_PLAY screen
    // (Story, Chapter Select, Endless, 5 Minutes to Kill) behind Save Slot selection.
    if (u32 fn = elf::find(
            "_ZN12LayoutWidget15getLayoutWidgetERKN5eastl10shared_ptrIN2im6layout6LayoutENS0_9allocatorENS0_17smart_ptr_deleterIS4_EEEERNS1_INS3_6EntityES5_NS6_ISB_EEEE")) {
        if (!cpu::hook_entry(fn, "LayoutWidget::getLayoutWidget", on_get_layout_widget))
            LOGW("[survival] could not hook LayoutWidget::getLayoutWidget");
    }
    if (fn_menu_state_transition) {
        if (!cpu::hook_entry(fn_menu_state_transition, "LayerMainMenu::stateTransition", on_main_menu_state_transition))
            LOGW("[survival] could not hook LayerMainMenu::stateTransition");
    }
    if (u32 fn = elf::find("_ZN13LayerMainMenu15onStringIdEventERK13StringIdEvent")) {
        if (!cpu::hook_entry(fn, "LayerMainMenu::onStringIdEvent", on_main_menu_string_event))
            LOGW("[survival] could not hook LayerMainMenu::onStringIdEvent");
    }
    if (u32 fn = elf::find("_ZN13LayerMainMenu17initLayoutWidgetsEv")) {
        if (!cpu::hook_entry(fn, "LayerMainMenu::initLayoutWidgets", on_main_menu_init_widgets))
            LOGW("[survival] could not hook LayerMainMenu::initLayoutWidgets");
    }
    if (u32 fn = elf::find("_ZN13LayerMainMenu12updateLayoutEi")) {
        if (!cpu::hook_entry(fn, "LayerMainMenu::updateLayout", on_main_menu_update_layout))
            LOGW("[survival] could not hook LayerMainMenu::updateLayout");
    }
    if (u32 fn = elf::find("_ZN13LayerMainMenu11clearLayoutEv")) {
        if (!cpu::hook_entry(fn, "LayerMainMenu::clearLayout", on_main_menu_clear_layout))
            LOGW("[survival] could not hook LayerMainMenu::clearLayout");
    }
    if (u32 fn = elf::find("_ZN13WidgetHandler11drawWidgetsERN2im14SpriteGraphicsE")) {
        if (!cpu::hook_entry(fn, "WidgetHandler::drawWidgets", on_widget_handler_draw_widgets))
            LOGW("[survival] could not hook WidgetHandler::drawWidgets");
    }

    if (available()) {
        settings::get_or_seed_int(kShowStatsKey, 0);
        const auto snapshot = [] {
            survival_hud::Snapshot s;
            s.active = g_active.load(std::memory_order_relaxed);
            if (!s.active) return s;
            std::lock_guard lk(g_mu);
            s.timed = g_sched.is_timed();
            s.clock_ms = g_sched.display_clock_ms();
            s.combo = g_sched.combo();
            s.combo_ms = g_sched.combo_ms_left();
            return s;
        };
        if (!survival_hud::install(snapshot)) LOGW("[survival] unrecognized game code: no combo, clock and Credits on the screen");
    }

    // Hook LayerGameWorld to present native retail Survival Results screens (UI_SURVIVAL_RESULTS_*)
    // on both death and 5 Minutes to Kill completion, with Replay / Levels / Home buttons.
    if (fn_gw_state_transition) {
        if (!cpu::hook_entry(fn_gw_state_transition, "LayerGameWorld::stateTransition",
                             on_game_world_state_transition)) {
            LOGW("[survival] could not hook LayerGameWorld::stateTransition");
        }
        if (u32 fn_get_layout = elf::find(
                "_ZN2im6layout10LayoutData9getLayoutERKN5eastl12basic_stringIwNS_20StringEASTLAllocatorEEE")) {
            const u32 ret = fn_gw_state_transition + kGameWorldStateTransGetLayoutOff;
            if (is_arm_bl_to(ret - 4u, fn_get_layout)) {
                g_gw_state_trans_get_layout_ret = ret;
                if (!cpu::hook_entry(fn_get_layout, "LayoutData::getLayout", on_layout_data_get_layout))
                    LOGW("[survival] could not hook LayoutData::getLayout");
            } else {
                LOGW("[survival] LayerGameWorld::stateTransition getLayout call site did not match expected bl");
            }
        }
        if (u32 fn_wh_get_widget = elf::find(
                "_ZN13WidgetHandler15getLayoutWidgetERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEE")) {
            const u32 ret = fn_gw_state_transition + kGameWorldStateTransBtnNoOff;
            if (is_arm_bl_to(ret - 4u, fn_wh_get_widget)) {
                g_gw_state_trans_btn_no_ret = ret;
                if (!cpu::hook_entry(fn_wh_get_widget, "WidgetHandler::getLayoutWidget",
                                     on_widget_handler_get_layout_widget)) {
                    LOGW("[survival] could not hook WidgetHandler::getLayoutWidget");
                }
            } else {
                LOGW("[survival] LayerGameWorld::stateTransition BTN_NO call site did not match expected bl");
            }
        }
    }
    if (u32 fn = elf::find(
            "_ZN14LayerGameWorld15getLayoutWidgetEN5eastl10shared_ptrIN2im6layout6LayoutENS0_9allocatorENS0_17smart_ptr_deleterIS4_EEEENS1_INS3_6EntityES5_NS6_IS9_EEEE")) {
        if (!cpu::hook_entry(fn, "LayerGameWorld::getLayoutWidget", on_game_world_get_layout_widget))
            LOGW("[survival] could not hook LayerGameWorld::getLayoutWidget");
    }
    if (u32 fn = elf::find("_ZN14LayerGameWorld15onStringIdEventERK13StringIdEvent")) {
        if (!cpu::hook_entry(fn, "LayerGameWorld::onStringIdEvent", on_game_world_string_event))
            LOGW("[survival] could not hook LayerGameWorld::onStringIdEvent");
    }

    // Hook SaveGame and LayerGameWorld so Chapter Select and Survival Mode carry over the
    // selected profile's character stats non-destructively without touching Story saves.
    if (u32 fn = elf::find("_ZNK8SaveGame11getSaveTypeEv")) {
        if (!cpu::hook_entry(fn, "SaveGame::getSaveType", on_save_get_save_type))
            LOGW("[survival] could not hook SaveGame::getSaveType");
    }
    if (u32 fn = elf::find("_ZN8SaveGame14saveCheckpointEP9GameWorld")) {
        if (!cpu::hook_entry(fn, "SaveGame::saveCheckpoint", on_save_write_blocked))
            LOGW("[survival] could not hook SaveGame::saveCheckpoint");
    }
    if (u32 fn = elf::find(
            "_ZN8SaveGame12markLevelEndERKN5eastl12basic_stringIwN2im20StringEASTLAllocatorEEEP9GameWorld")) {
        if (!cpu::hook_entry(fn, "SaveGame::markLevelEnd", on_save_write_blocked))
            LOGW("[survival] could not hook SaveGame::markLevelEnd");
    }
    if (u32 fn = elf::find("_ZN14LayerGameWorld17onFadeOutFinishedEv")) {
        if (!cpu::hook_entry(fn, "LayerGameWorld::onFadeOutFinished", on_game_world_fade_out_finished))
            LOGW("[survival] could not hook LayerGameWorld::onFadeOutFinished");
    }
    if (u32 fn = elf::find("_ZN18GameObjectPlayable12toSerializedERN2im13serialization6ObjectE")) {
        if (!cpu::hook_entry(fn, "GameObjectPlayable::toSerialized", on_player_to_serialized))
            LOGW("[survival] could not hook GameObjectPlayable::toSerialized");
    }
    if (u32 fn = elf::find("_ZN9Inventory14fromSerializedERN2im13serialization6ObjectE")) {
        if (!cpu::hook_entry(fn, "Inventory::fromSerialized", on_inventory_from_serialized))
            LOGW("[survival] could not hook Inventory::fromSerialized");
    }
    if (u32 fn = elf::find("_ZN18GameObjectPlayable6pickupER4Itema")) {
        if (!cpu::hook_entry(fn, "GameObjectPlayable::pickup", on_player_pickup))
            LOGW("[survival] could not hook GameObjectPlayable::pickup");
    }
    if (u32 fn = elf::find("_ZN8Settings12clearProfileEi")) {
        if (!cpu::hook_entry(fn, "Settings::clearProfile", on_settings_clear_profile))
            LOGW("[survival] could not hook Settings::clearProfile");
    }
}

bool available() { return g_arena_count > 0; }
int available_arena_count() { return g_arena_count; }
bool ipad_menu_art_available() { return g_arena_count > 0 && !g_ipad_ui_frontend_path.empty(); }
bool arena_available(int n) { return n >= 1 && n <= 4 && g_arena_present[std::size_t(n - 1)]; }
bool is_active() { return g_active.load(std::memory_order_relaxed); }
bool results_freeze_active() {
    return g_active.load(std::memory_order_relaxed) && g_results_freeze.load(std::memory_order_relaxed);
}
bool select_screen_open() {
    return g_on_custom_menu.load(std::memory_order_relaxed) &&
           is_select_state(static_cast<u32>(g_active_select_state)) && !g_select_needs_init;
}
bool unlock_notice_open() {
    if (g_main_menu < kMinValidGuestPtr || !mem::range_mapped(g_main_menu + kMainMenuStateOffset, 4)) return false;
    const u32 st = mem::r32(g_main_menu + kMainMenuStateOffset);
    return st == static_cast<u32>(MainMenuState::HardUnlocked) || st == static_cast<u32>(MainMenuState::NewGamePlusUnlocked);
}
bool select_can_page(int dir) {
    if (!select_screen_open()) return false;
    const int next = g_select_page + dir;
    return next >= 0 && next < survival_core::select_page_count(select_total_items(g_active_select_state));
}
bool select_page(int dir, bool step_back) {
    if (!select_can_page(dir)) return false;
    g_pending_page_turn = dir;
    g_pending_page_step_back = step_back;
    return true;
}
bool suppress_campaign_saves() { return is_non_story_session(); }

void set_startup_arena(int n) {
    if (!survival_core::find_arena_by_number(n)) return;
    g_startup_arena = n;
    g_startup_wait_frames = kStartupLaunchFrames;
}

int startup_arena() { return g_startup_arena; }

std::shared_ptr<const std::vector<u8>> asset(const std::string& normalized_path) {
    if (g_arena_count == 0) return nullptr;
    std::lock_guard lk(g_mu);

    if (normalized_path == "published/data/level_index.sb") {
        if (!g_patched_level_index && !g_ipad_level_index_path.empty()) {
            const auto raw = read_host_file(g_ipad_level_index_path);
            std::vector<u8> patched;
            int count = 0;
            if (survival_core::patch_level_index_for_survival(raw, patched, &count)) {
                g_patched_level_index = std::make_shared<const std::vector<u8>>(std::move(patched));
                LOGI("[survival] merged %d Survival arena entries into level_index.sb", count);
            } else {
                LOGW("[survival] failed to patch iPad level_index.sb; falling back to Android level_index.sb");
            }
        }
        return g_patched_level_index;
    }

    if (normalized_path == "published/texturepacks_ui/ui_frontend.m3g" && !g_ipad_ui_frontend_path.empty()) {
        if (!g_ipad_ui_frontend) {
            auto bytes = read_host_file(g_ipad_ui_frontend_path);
            if (!bytes.empty()) {
                g_ipad_ui_frontend = std::make_shared<const std::vector<u8>>(std::move(bytes));
                LOGI("[survival] serving iPad ui_frontend.m3g with Play/Survival UI sprites (%zu bytes)",
                     g_ipad_ui_frontend->size());
            }
        }
        return g_ipad_ui_frontend;
    }

    if (normalized_path == "published/texturepacks_ui/ui_ingame.m3g" && !g_ipad_ui_ingame_path.empty()) {
        if (!g_ipad_ui_ingame) {
            auto bytes = read_host_file(g_ipad_ui_ingame_path);
            if (!bytes.empty()) {
                g_ipad_ui_ingame = std::make_shared<const std::vector<u8>>(std::move(bytes));
                LOGI("[survival] serving iPad ui_ingame.m3g with Survival Results UI sprites (%zu bytes)",
                     g_ipad_ui_ingame->size());
            }
        }
        return g_ipad_ui_ingame;
    }

    if (normalized_path == "published/texturepacks_ui/checkpoints.m3g" && !g_ipad_checkpoints_path.empty()) {
        if (!g_ipad_checkpoints) {
            auto bytes = read_host_file(g_ipad_checkpoints_path);
            if (!bytes.empty()) {
                g_ipad_checkpoints = std::make_shared<const std::vector<u8>>(std::move(bytes));
                LOGI("[survival] serving iPad checkpoints.m3g with Chapter + Survival arena thumbnails (%zu bytes)",
                     g_ipad_checkpoints->size());
            }
        }
        return g_ipad_checkpoints;
    }

    constexpr std::string_view kMapsPrefix = "published/maps/";
    if (normalized_path.starts_with(kMapsPrefix)) {
        const std::string_view fname = std::string_view(normalized_path).substr(kMapsPrefix.size());
        const auto* arena = survival_core::find_arena_by_map(fname);
        if (arena && g_arena_present[std::size_t(arena->number - 1)]) {
            auto it = g_map_cache.find(normalized_path);
            if (it != g_map_cache.end()) return it->second;
            const std::string full =
                host_file::utf8(host_file::path(g_ios_assets_dir) / "published" / "maps" / arena->map_file);
            auto bytes = read_host_file(full);
            if (!bytes.empty()) {
                auto ptr = std::make_shared<const std::vector<u8>>(std::move(bytes));
                g_map_cache[normalized_path] = ptr;
                return ptr;
            }
        }
    }
    return nullptr;
}

void append_map_listings(std::vector<std::string>& filenames) {
    if (g_arena_count == 0) return;
    for (std::size_t i = 0; i < survival_core::kArenas.size(); ++i) {
        if (!g_arena_present[i]) continue;
        const std::string f = survival_core::kArenas[i].map_file;
        if (std::find(filenames.begin(), filenames.end(), f) == filenames.end()) {
            filenames.push_back(f);
        }
    }
}

void on_level_load(const std::string& level_id) {
    survival_hud::reset();
    survival_sounds::stop();
    g_results_count.stop();
    g_main_menu = 0;
    clear_custom_menu_widgets();
    g_active_select_state = MainMenuState::MainMenu;
    g_on_custom_menu.store(false, std::memory_order_relaxed);
    g_pending_menu_back.store(false, std::memory_order_relaxed);
    g_results_freeze.store(false, std::memory_order_relaxed);
    g_layer_game_world = 0;
    reset_story_reward_state(false);

    const auto* arena = survival_core::find_arena_by_id(level_id);
    if (!arena || !arena_available(arena->number)) {
        if (g_active.exchange(false, std::memory_order_relaxed)) {
            std::lock_guard lk(g_mu);
            save_personal_bests_locked();
            bank_survival_rewards_locked();
            g_active_arena_num = 0;
            g_zones_bound = false;
            g_gear_granted = false;
            g_gameplay_started = false;
            g_pending_heal_hp = 0;
            g_bound_world = 0;
            g_zone_addrs.clear();
            g_counted_deaths.clear();
            g_last_hit_ids.clear();
            g_blast_ids.clear();
        g_wander_retry.clear();
            LOGI("[survival] exited Survival Mode");
        }
        apply_survival_update_range(false);
        g_pending_survival.store(false, std::memory_order_relaxed);

        bool entering_chapter_replay = false;
        {
            std::lock_guard lk(g_mu);
            if (g_pending_chapter_replay.load(std::memory_order_relaxed) && level_id == g_pending_chapter_level) {
                g_active_chapter_level = level_id;
                g_pending_chapter_level.clear();
                entering_chapter_replay = true;
            } else if (g_chapter_replay_active.load(std::memory_order_relaxed) &&
                       level_id == g_active_chapter_level) {
                // Restarting the same replayed chapter after death keeps Chapter Replay active.
                entering_chapter_replay = true;
            } else {
                g_pending_chapter_level.clear();
                g_active_chapter_level.clear();
            }
        }
        g_pending_chapter_replay.store(false, std::memory_order_relaxed);
        g_chapter_replay_active.store(entering_chapter_replay, std::memory_order_relaxed);
        if (entering_chapter_replay) {
            LOGI("[survival] Chapter Replay active for %s (Story saves suppressed)", level_id.c_str());
        } else {
            clear_profile_chapter_replay_flags();
        }
        return;
    }

    {
        std::lock_guard lk(g_mu);
        g_pending_chapter_level.clear();
        g_active_chapter_level.clear();
    }
    g_pending_chapter_replay.store(false, std::memory_order_relaxed);
    g_chapter_replay_active.store(false, std::memory_order_relaxed);

    auto map_bytes = asset(std::string("published/maps/") + arena->map_file);
    survival_core::ScenePlan plan;
    if (!map_bytes || !survival_core::parse_survival_scene(*map_bytes, plan)) {
        LOGW("[survival] failed to parse DSSurvivalComponent wave plan from %s", arena->map_file);
        g_active.store(false, std::memory_order_relaxed);
        g_pending_survival.store(false, std::memory_order_relaxed);
        apply_survival_update_range(false);
        return;
    }

    // --survival earns nothing for Story until a slot is picked.
    const bool slot_picked = g_selected_profile_slot >= 0 && g_selected_profile_slot < kProfileSlotCount;
    const int bests_slot = survival_core::slot_for_bests(g_selected_profile_slot);
    const int reward_slot = slot_picked || g_startup_arena == 0 ? bests_slot : kNoProfileSelected;

    std::lock_guard lk(g_mu);
    if (g_active.load(std::memory_order_relaxed)) {
        save_personal_bests_locked();
        bank_survival_rewards_locked();
    }
    const survival_core::Mode mode = g_next_launch_mode;
    g_active_arena_num = arena->number;
    g_sched.reset(plan, mode);
    g_zones_bound = false;
    g_gear_granted = false;
    g_gameplay_started = false;
    g_best_updated = false;
    g_nodes_found = 0;
    g_rewards_banked = false;
    g_reward_slot = reward_slot;
    g_bests_slot = bests_slot;
    g_pending_heal_hp = 0;
    g_last_ticks = SDL_GetTicks();
    g_last_ai_diag_ticks = 0;
    g_rng.seed(g_last_ticks ^ u32(arena->number * kArenaSeedSalt));
    g_bound_world = 0;
    g_zone_addrs.clear();
    g_counted_deaths.clear();
    g_last_hit_ids.clear();
    g_blast_ids.clear();
    g_wander_retry.clear();
    g_active.store(true, std::memory_order_relaxed);
    g_pending_survival.store(false, std::memory_order_relaxed);
    apply_survival_update_range(true);
    set_item_limit();
    LOGI("[survival] started arena %d: %s (%s, %zu waves, %zu spawn zones)", arena->number, arena->title,
         mode == survival_core::Mode::Timed ? "5 Minutes to Kill" : "Endless", plan.waves.size(), plan.zones.size());
}

bool launch_arena(int n, bool timed) {
    if (!arena_available(n)) return false;
    std::lock_guard lk(g_mu);
    g_pending_launch_arena = n;
    g_pending_launch_mode = timed ? survival_core::Mode::Timed : survival_core::Mode::Endless;
    g_pending_launch_chapter.clear();
    g_pending_survival.store(true, std::memory_order_relaxed);
    return true;
}

void game_frame(u32 world, u32 player) {
    // Handle deferred Escape -> Back on native UI_PLAY / Survival Select / Chapter Select screens.
    if (g_pending_menu_back.exchange(false, std::memory_order_relaxed)) {
        if (!world && g_main_menu >= kMinValidGuestPtr && fn_menu_state_transition &&
            mem::range_mapped(g_main_menu + kMainMenuStateOffset, 4)) {
            const u32 st = mem::r32(g_main_menu + kMainMenuStateOffset);
            if (st == static_cast<u32>(MainMenuState::PlayModeSelect)) {
                cpu::call(fn_menu_state_transition, {g_main_menu, static_cast<u32>(MainMenuState::Profile)});
            } else if (is_select_state(st)) {
                cpu::call(fn_menu_state_transition, {g_main_menu, static_cast<u32>(MainMenuState::PlayModeSelect)});
            }
        }
        return;
    }

    // Handle a page turn requested by the keyboard or controller on Survival / Chapter Select.
    if (const int dir = std::exchange(g_pending_page_turn, 0); dir != 0 && !world && select_screen_open() &&
                                                               g_main_menu >= kMinValidGuestPtr) {
        turn_select_page(g_main_menu, dir, g_pending_page_step_back);
    }

    if (world && player) equip_for_map(player);

    // --survival N: launch as the menu does, once the title screen has been up for a moment.
    if (g_startup_wait_frames >= 0 && !world && g_main_menu >= kMinValidGuestPtr &&
        mem::range_mapped(g_main_menu + kMainMenuStateOffset, 4) &&
        mem::r32(g_main_menu + kMainMenuStateOffset) == static_cast<u32>(MainMenuState::MainMenu) &&
        g_startup_wait_frames-- == 0) {
        launch_arena(g_startup_arena);
    }

    // Handle deferred arena or chapter launches on the main/game thread.
    int to_launch = 0;
    survival_core::Mode to_launch_mode = survival_core::Mode::Endless;
    std::string to_launch_chapter;
    {
        std::lock_guard lk(g_mu);
        if (g_pending_launch_arena > 0) {
            to_launch = g_pending_launch_arena;
            to_launch_mode = g_pending_launch_mode;
            g_pending_launch_arena = 0;
        } else if (!g_pending_launch_chapter.empty()) {
            to_launch_chapter = std::move(g_pending_launch_chapter);
            g_pending_launch_chapter.clear();
        }
    }
    if (to_launch > 0) {
        trigger_level_load_now(to_launch, to_launch_mode);
        return;
    }
    if (!to_launch_chapter.empty()) {
        trigger_chapter_load_now(to_launch_chapter);
        return;
    }

    if (!g_active.load(std::memory_order_relaxed)) {
        g_run_end.reset();
        if (!is_non_story_session() && world && player) {
            maybe_apply_story_survival_rewards(player);
            tick_story_toast();
        }
        return;
    }
    watch_run_end(player);
    tick_results_page();
    if (g_results_freeze.load(std::memory_order_relaxed)) {
        survival_sounds::alarm(false);
        return;
    }
    if (!world || !player) return;

    apply_survival_update_range(true);
    log_verbose_survival_ai_diag(world, player);

    const u32 now = SDL_GetTicks();
    int dt_ms = 0;
    bool need_starter_kit = false;
    {
        std::lock_guard lk(g_mu);
        if (g_last_ticks != 0 && now >= g_last_ticks) dt_ms = int(now - g_last_ticks);
        g_last_ticks = now;
        if (!g_zones_bound || g_bound_world != world) {
            bind_spawn_zones_locked(world);
        }
        if (!g_gear_granted) {
            g_gear_granted = true;
            need_starter_kit = true;
        }
    }
    if (need_starter_kit) {
        const bool granted_cutter = apply_starter_kit(player);
        const bool nightmare = is_nightmare();
        {
            std::lock_guard lk(g_mu);
            g_sched.set_heals(!nightmare);
        }
        LOGI("[survival] initialized Survival loadout (profile_carryover=%d starter_cutter_granted=%d, health/stasis full%s)",
             g_used_profile_loadout ? 1 : 0, granted_cutter ? 1 : 0, nightmare ? "; Nightmare: nothing heals" : "");
    }

    // Do not advance survival timers or spawn enemies while paused or menus are open.
    if (!input::controls_active()) return;

    int pending_heal = 0;
    {
        std::lock_guard lk(g_mu);
        g_gameplay_started = true;
        pending_heal = g_pending_heal_hp;
        g_pending_heal_hp = 0;
    }

    // Apply the deferred combo health bonus safely on the game thread.
    if (pending_heal > 0 && fn_player_get_health_max && fn_player_set_health &&
        mem::range_mapped(player + kPlayerHealthOffset, 4)) {
        const u32 cur_bits = mem::r32(player + kPlayerHealthOffset);
        float cur_hp = 0.0f;
        std::memcpy(&cur_hp, &cur_bits, 4);
        const u32 max_bits = cpu::call(fn_player_get_health_max, {player});
        float max_hp = 0.0f;
        std::memcpy(&max_hp, &max_bits, 4);
        if (std::isfinite(cur_hp) && std::isfinite(max_hp) && cur_hp > 0.0f && max_hp > 0.0f && cur_hp < max_hp) {
            const float next_hp = std::min(max_hp, cur_hp + float(pending_heal));
            u32 next_bits = 0;
            std::memcpy(&next_bits, &next_hp, 4);
            cpu::call(fn_player_set_health, {player, next_bits, 0});
        }
    }

    // Query live native enemy counts and EA's Survival Tweaks caps.
    const int alive_enemies = fn_world_keep_alive ? int(cpu::call(fn_world_keep_alive, {world})) : 0;
    const bool brute_alive =
        fn_world_obj_alive
            ? (int(cpu::call(fn_world_obj_alive, {world, static_cast<u32>(survival_core::EnemyKind::Brute)})) > 0 ||
               int(cpu::call(fn_world_obj_alive, {world, static_cast<u32>(survival_core::EnemyKind::UberBrute)})) > 0)
            : false;
    int max_normal = survival_core::Scheduler::kDefaultMaxEnemies;
    int max_with_brute = survival_core::Scheduler::kDefaultMaxWithBrute;
    if (fn_tweaks_get) {
        const u32 tw = cpu::call(fn_tweaks_get);
        if (tw >= kMinValidGuestPtr && mem::range_mapped(tw + kTweaksMaxEnemiesOffset, 8)) {
            const int mn = int(mem::r32(tw + kTweaksMaxEnemiesOffset));
            const int mb = int(mem::r32(tw + kTweaksMaxWithBruteOffset));
            if (mn >= kMinTweaksMaxEnemies && mn <= kMaxTweaksMaxEnemies) max_normal = mn;
            if (mb >= kMinTweaksMaxWithBrute && mb <= kMaxTweaksMaxWithBrute) max_with_brute = mb;
        }
    }

    std::vector<std::size_t> due_waves;
    bool just_finished = false;
    int fin_arena = 0, fin_kills = 0, fin_score = 0, fin_credits = 0;
    {
        std::lock_guard lk(g_mu);
        const bool was_finished = g_sched.is_finished();
        const int combo_before = g_sched.combo();
        g_sched.tick(dt_ms, alive_enemies, brute_alive, max_normal, max_with_brute, due_waves);
        survival_hud::tick(std::min(dt_ms, survival_core::Scheduler::kMaxTickMs), g_sched.combo());
        if (survival_sounds::is_loss(combo_before, g_sched.combo())) survival_sounds::play(survival_sounds::Sound::combo_lost);
        survival_sounds::alarm(survival_sounds::alarm_wanted(g_sched.is_timed(), g_sched.display_clock_ms()));
        if (!was_finished && g_sched.is_finished()) {
            save_personal_bests_locked();
            bank_survival_rewards_locked();
            just_finished = true;
            fin_arena = g_active_arena_num;
            fin_kills = g_sched.kills();
            fin_score = g_sched.score();
            fin_credits = g_sched.credits_earned();
        }
    }
    if (just_finished) {
        g_results_freeze.store(true, std::memory_order_relaxed);
        LOGI("[survival] 5 Minutes to Kill complete: arena=%d kills=%d score=%d credits=%d -> opening retail results screen",
             fin_arena, fin_kills, fin_score, fin_credits);
        if (g_layer_game_world >= kMinValidGuestPtr && fn_gw_state_transition) {
            cpu::call(fn_gw_state_transition,
                      {g_layer_game_world, static_cast<u32>(GameWorldState::EndScreenFadeIn)});
        }
        return;
    }
    if (due_waves.empty() || !fn_spawnzone_spawn) return;
    const bool allow = !fn_player_allow_spawns || (cpu::call(fn_player_allow_spawns, {player}) & 0xffu) != 0;
    if (!allow) {
        static bool logged_block = false;
        if (!logged_block) {
            logged_block = true;
            LOGI("[survival] spawn waiting: player->allowSpawns()==0 (alive=%d)", alive_enemies);
        }
        return;
    }

    const objs::Vec3 ppos = objs::pos(player);
    struct CandidateZone {
        u32 addr = 0;
        float rmin = 0.0f;
        float rmax = kDefaultMaxSpawnRange;
        std::string actor_name;
        std::string spawn_type;
    };
    struct WavePool {
        std::size_t wi = 0;
        std::vector<CandidateZone> cands;
        std::vector<std::pair<std::size_t, float>> preferred_in_range;
        std::vector<std::pair<std::size_t, float>> in_range;
        std::vector<std::pair<std::size_t, float>> far_fallback;
        std::vector<std::pair<std::size_t, float>> any_fallback;
        bool farther_zone_busy = false;
    };

    std::vector<WavePool> wave_pools;
    wave_pools.reserve(due_waves.size());
    for (const std::size_t wi : due_waves) {
        WavePool wp;
        wp.wi = wi;
        {
            std::lock_guard lk(g_mu);
            const auto& plan = g_sched.plan();
            if (wi >= plan.waves.size()) continue;
            const auto& w = plan.waves[wi];
            const std::size_t zcount = w.zone_indices.size();
            if (zcount == 0) continue;
            const std::size_t start_cur = g_sched.zone_cursor(wi);
            wp.cands.reserve(zcount);
            for (std::size_t k = 0; k < zcount; ++k) {
                const std::size_t zi = w.zone_indices[(start_cur + k) % zcount];
                if (zi >= g_zone_addrs.size()) continue;
                const u32 addr = g_zone_addrs[zi];
                if (addr < kMinValidGuestPtr || !mem::range_mapped(addr + kSpawnZoneSurvivalFlagOffset, 1)) continue;
                const auto& zs = plan.zones[zi];
                wp.cands.push_back({addr, zs.range_min, zs.range_max > 0.0f ? zs.range_max : kDefaultMaxSpawnRange,
                                    zs.actor_name, zs.spawn_type});
            }
        }

        // Prefer idle zones within a brisk combat band (7..22 m) inside each zone's authored
        // [FromPlayerRangeMin, FromPlayerRangeMax] so large arenas stay intense, falling back
        // to the nearest-distance band (+8 m slack) rather than 60+ m far-wall spawners.
        for (std::size_t ci = 0; ci < wp.cands.size(); ++ci) {
            const auto& c = wp.cands[ci];
            const u32 state = mem::r32(c.addr + kSpawnZoneStateOffset);
            const u32 cur_enemy = mem::r32(c.addr + kSpawnZoneCurrentEnemyOffset);
            const bool is_idle = (state == static_cast<u32>(SpawnZoneState::Idle) ||
                                  state == static_cast<u32>(SpawnZoneState::Finished));
            const objs::Vec3 zpos = objs::pos(c.addr);
            const float dx = zpos.x - ppos.x, dy = zpos.y - ppos.y, dz = zpos.z - ppos.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!is_idle || cur_enemy != 0) {  // currently busy spawning
                if (dist >= survival_core::kPreferredMinSpawnDist) wp.farther_zone_busy = true;
                continue;
            }
            switch (survival_core::classify_spawn_distance(dist, c.rmin, c.rmax)) {
            case survival_core::SpawnPoolTier::PreferredInRange:
                wp.preferred_in_range.push_back({ci, dist});
                break;
            case survival_core::SpawnPoolTier::InRange:
                wp.in_range.push_back({ci, dist});
                break;
            case survival_core::SpawnPoolTier::FarFallback:
                wp.far_fallback.push_back({ci, dist});
                break;
            case survival_core::SpawnPoolTier::AnyFallback:
                wp.any_fallback.push_back({ci, dist});
                break;
            }
        }
        if (!wp.preferred_in_range.empty() || !wp.in_range.empty() || !wp.far_fallback.empty() ||
            !wp.any_fallback.empty()) {
            wave_pools.push_back(std::move(wp));
        }
    }

    // Pass 1: pick the first due wave that has an idle zone in the preferred 7..22 m combat band.
    // Pass 2: otherwise pick from the nearest-distance band (+8 m slack) of the top due wave, skipping
    // zones closer than 7 m when any tier has a farther one. A wave with only closer zones free waits
    // for a busy farther one and lets the next due wave go first.
    const CandidateZone* chosen = nullptr;
    std::size_t chosen_wi = 0;
    float chosen_dist = 0.0f;
    for (const auto& wp : wave_pools) {
        if (!wp.preferred_in_range.empty()) {
            const std::size_t pick =
                std::uniform_int_distribution<std::size_t>(0, wp.preferred_in_range.size() - 1)(g_rng);
            chosen = &wp.cands[wp.preferred_in_range[pick].first];
            chosen_dist = wp.preferred_in_range[pick].second;
            chosen_wi = wp.wi;
            break;
        }
    }
    for (const auto& wp : wave_pools) {
        if (chosen) break;
        const auto distances = [](const std::vector<std::pair<std::size_t, float>>& zones) {
            std::vector<float> out;
            out.reserve(zones.size());
            for (const auto& zone : zones) out.push_back(zone.second);
            return out;
        };
        const auto tier = survival_core::select_fallback_tier(distances(wp.in_range), distances(wp.far_fallback),
                                                              distances(wp.any_fallback));
        const auto& pool = tier == survival_core::SpawnPoolTier::InRange       ? wp.in_range
                           : tier == survival_core::SpawnPoolTier::FarFallback ? wp.far_fallback
                                                                               : wp.any_fallback;
        const std::vector<float> dists = distances(pool);
        const auto band = survival_core::select_nearest_band_indices(
            dists, survival_core::kFallbackNearestSlackMeters, survival_core::kPreferredMinSpawnDist);
        if (band.empty()) continue;
        if (survival_core::should_wait_for_farther_zone(dists[band.front()], wp.farther_zone_busy, alive_enemies)) {
            continue;
        }
        const std::size_t pick = band[std::uniform_int_distribution<std::size_t>(0, band.size() - 1)(g_rng)];
        chosen = &wp.cands[pool[pick].first];
        chosen_dist = pool[pick].second;
        chosen_wi = wp.wi;
    }
    if (chosen) {
        // Re-assert idle + reusable flags before spawning so the zone always resets cleanly.
        mem::w32(chosen->addr + kSpawnZoneStateOffset, static_cast<u32>(SpawnZoneState::Idle));
        mem::w8(chosen->addr + kSpawnZoneReusableOffset, 1);
        mem::w8(chosen->addr + kSpawnZoneSurvivalFlagOffset, 1);
        cpu::call(fn_spawnzone_spawn, {chosen->addr});
        const u32 enemy = mem::r32(chosen->addr + kSpawnZoneCurrentEnemyOffset);
        int total_spawns = 0;
        {
            std::lock_guard lk(g_mu);
            // What was at this address before is gone: its death is not this one's.
            g_counted_deaths.erase(enemy);
            g_last_hit_ids.erase(enemy);
            g_sched.on_wave_spawned(chosen_wi);
            total_spawns = g_sched.total_spawns();
        }
        const int alive_after = fn_world_keep_alive ? int(cpu::call(fn_world_keep_alive, {world})) : -1;
        if (total_spawns <= 5) {
            LOGI("[survival] spawn #%d wave=%zu zone=%s type=%s dist=%.1fm alive=%d->%d", total_spawns, chosen_wi + 1,
                 chosen->actor_name.c_str(), chosen->spawn_type.c_str(), chosen_dist, alive_enemies, alive_after);
        } else {
            LOGD("[survival] spawn #%d wave=%zu zone=%s type=%s dist=%.1fm alive=%d->%d", total_spawns, chosen_wi + 1,
                 chosen->actor_name.c_str(), chosen->spawn_type.c_str(), chosen_dist, alive_enemies, alive_after);
        }
    }
}

bool event(const SDL_Event& e) {
    if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONDOWN || (e.type == SDL_KEYDOWN && !e.key.repeat)) {
        g_results_skip.store(true, std::memory_order_relaxed);
    }
    // Handle Escape -> Back while on native UI_PLAY / Survival Select / Chapter Select screens.
    if (g_on_custom_menu.load(std::memory_order_relaxed) && e.type == SDL_KEYDOWN && !e.key.repeat &&
        e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
        g_pending_menu_back.store(true, std::memory_order_relaxed);
        return true;
    }
    return false;
}

void draw(int screen_w, int screen_h) {
    const float sw = float(screen_w), sh = float(screen_h);

    // 0. Brief Story Mode toast when banked Survival rewards are added to the hero's inventory.
    if (!g_active.load(std::memory_order_relaxed) && input::controls_active()) {
        std::string text;
        {
            std::lock_guard lk(g_mu);
            if (g_story_toast_ms > 0) text = survival_core::story_rewards_message(g_story_toast_amount);
        }
        if (!text.empty()) {
            const float px = std::max(1.6f, sh / 290.0f);
            const char* msg = text.c_str();
            const float tw = hle::overlay_text(-10000, -10000, px, msg, 0);
            const float tx = (sw - tw) * 0.5f;
            const float ty = 12.0f * px;
            hle::overlay_rect(tx - 5 * px, ty - 3 * px, tw + 10 * px, 13 * px, 0x061018d8u);
            hle::overlay_text(tx, ty, px, msg, 0xffd860ffu);
        }
    }

    // 1. Our own line of numbers and the wave messages, which the iPad game does not have: only if asked for. They stay
    // below the game's display (survival_hud.cpp), and are hidden in menus, whose buttons are there, and on the results page.
    if (settings::get_int(kShowStatsKey, 0) && input::controls_active() && available() && g_active.load(std::memory_order_relaxed) &&
        !g_results_freeze.load(std::memory_order_relaxed)) {
        int arena_num = 0, kills = 0, score = 0, wave = 0, total_waves = 0, bonus_ms = 0;
        int credits = 0, credit_bonus = 0;
        u64 clock_ms = 0;
        bool started = false, run_over = false, timed = false;
        std::string banner;
        {
            std::lock_guard lk(g_mu);
            started = g_gameplay_started;
            arena_num = g_active_arena_num;
            kills = g_sched.kills();
            score = g_sched.score();
            wave = g_sched.current_wave();
            total_waves = g_sched.total_waves();
            clock_ms = g_sched.display_clock_ms();
            bonus_ms = g_sched.last_time_bonus_ms();
            credits = g_sched.credits_earned();
            credit_bonus = g_sched.last_credits_bonus();
            run_over = g_sched.is_run_over();
            timed = g_sched.is_timed();
            banner = g_sched.banner_text();
        }
        if (started && !run_over) {
            const auto* arena = survival_core::find_arena_by_number(arena_num);
            const char* title = arena ? arena->title : "SURVIVAL";
            const float px = std::max(1.5f, sh / 300.0f);
            char wave_str[24];
            if (total_waves > 0 && wave >= total_waves) {
                std::snprintf(wave_str, sizeof wave_str, "WAVE MAX");
            } else {
                std::snprintf(wave_str, sizeof wave_str, "WAVE %d", wave);
            }
            std::string clock_str = survival_core::format_time(clock_ms);
            if (timed && bonus_ms > 0) {
                clock_str += " (" + survival_core::format_time_bonus(bonus_ms) + ")";
            }
            char credit_str[40];
            if (credit_bonus > 0) {
                std::snprintf(credit_str, sizeof credit_str, "CR %d (+%d)", credits, credit_bonus);
            } else {
                std::snprintf(credit_str, sizeof credit_str, "CR %d", credits);
            }
            char hud[256];
            const char* prefix = timed ? "5 MIN | " : "";
            std::snprintf(hud, sizeof hud, "%s%s | %s | %s | KILLS %d | SCORE %d | %s", prefix, title,
                          clock_str.c_str(), wave_str, kills, score, credit_str);
            const u32 hud_color =
                (timed && clock_ms <= kTimedLowClockWarningMs) ? 0xff9040ffu : 0x70e8ffffu;
            float hud_px = px;
            float tw = hle::overlay_text(-10000, -10000, hud_px, hud, 0);
            const float max_hud_w = sw - 14.0f * px;
            if (tw > max_hud_w && tw > 1.0f) {
                hud_px = std::max(1.0f, hud_px * (max_hud_w / tw));
                tw = hle::overlay_text(-10000, -10000, hud_px, hud, 0);
            }
            const float hx = (sw - tw) * 0.5f;
            const float hy = survival_hud::bottom() * sh + 4.0f * hud_px;  // also clear of the FPS counter
            hle::overlay_rect(hx - 4 * hud_px, hy - 3 * hud_px, tw + 8 * hud_px, 13 * hud_px, 0x061018c8u);
            hle::overlay_text(hx, hy, hud_px, hud, hud_color);

            if (!banner.empty()) {
                const float bpx = px * 1.25f;
                const float bw = hle::overlay_text(-10000, -10000, bpx, banner.c_str(), 0);
                const float bx = (sw - bw) * 0.5f;
                const float by = hy + 16.0f * px;
                hle::overlay_rect(bx - 4 * bpx, by - 2 * bpx, bw + 8 * bpx, 11 * bpx, 0x180808c8u);
                hle::overlay_text(bx, by, bpx, banner.c_str(), 0xffb060ffu);
            }
        }
    }
}

companion::SurvivalState companion_state() {
    companion::SurvivalState out;
    if (!g_active.load(std::memory_order_relaxed)) return out;
    std::lock_guard lk(g_mu);
    const auto* arena = survival_core::find_arena_by_number(g_active_arena_num);
    out.active = arena != nullptr;
    out.arena = arena ? arena->title : "";
    out.timed = g_sched.is_timed();
    out.clock_ms = g_sched.display_clock_ms();
    out.wave = g_sched.current_wave();
    out.score = g_sched.score();
    out.best_score = get_best_score(g_bests_slot, g_active_arena_num, out.timed);
    out.kills = g_sched.kills();
    out.credits = g_sched.credits_earned();
    return out;
}

std::string status_summary() {
    if (!available()) return "survival mode unavailable: import an iPad IPA with --ipa first";
    std::string out = "Survival arenas (use /survival_1 .. /survival_4 or Play menu), best Endless runs of save slot " +
                      std::to_string(menu_slot() + 1) + ":";
    for (int i = 0; i < 4; ++i) {
        const auto& a = survival_core::kArenas[std::size_t(i)];
        if (!g_arena_present[std::size_t(i)]) continue;
        out += " [" + std::to_string(a.number) + "] " + a.title;
        const int bt = get_best_time_sec(menu_slot(), a.number);
        const int bs = get_best_score(menu_slot(), a.number, false);
        if (bt > 0 || bs > 0) {
            out += " (best " + survival_core::format_time(u64(bt) * 1000u) + " / " + std::to_string(bs) + ")";
        }
    }
    return out;
}

}  // namespace survival
