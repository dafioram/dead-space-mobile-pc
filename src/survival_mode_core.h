// Pure C++20 Survival Mode data parsers, wave scheduler, scoring, and save-safety predicates.
// Zero SDL or guest-memory dependencies so all logic can be unit-tested standalone.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "sbin.h"

namespace survival_core {

enum class Mode {
    Endless = 0,
    Timed = 1,  // 5 Minutes to Kill
};

// Native GameObject::Type IDs for Necromorphs (verified from GameWorld::createObject & iPad GetObjectSurvivalTimePlus).
enum class EnemyKind : std::uint32_t {
    Unknown = 0u,
    Boss = 0x18u,
    Brute = 0x19u,
    UberBrute = 0x1au,
    Exploder = 0x1bu,
    UberExploder = 0x1cu,
    Lurker = 0x1du,
    UberLurker = 0x1eu,
    Pregnant = 0x1fu,
    UberPregnant = 0x20u,
    Swarm = 0x21u,
    Slasher = 0x22u,
    SlasherAlt = 0x23u,
    UberSlasher = 0x24u,
};

inline constexpr bool is_brute_enemy(EnemyKind kind) {
    return kind == EnemyKind::Brute || kind == EnemyKind::UberBrute;
}

inline constexpr bool is_lurker_enemy(EnemyKind kind) {
    return kind == EnemyKind::Lurker || kind == EnemyKind::UberLurker;
}

// Identifies duplicated upper/ceiling path nodes (such as Miner Threat's disconnected +2.7..3.0 m
// Lurker layer) that sit directly above a lower floor node so ground Necromorphs never snap to them.
struct PathNodePos {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline constexpr float kUpperTwinMaxHorizDist = 1.0f;
inline constexpr float kUpperTwinMinVertGap = 2.0f;

// Survival direct-chase ramp & ground-continuity predicates.
// Native ActionChasePlayer::canUseDirectPath() requires |dy| < 2.0 m and never checks for
// floor gaps, so enemies stall on 3 m ramps while still charging straight into open railings
// across same-height chasms. Pairing walkable-ramp relaxation (< 6 m, <= 0.65 rise/run) with
// a ground-continuity ray probe solves both.
inline constexpr float kDirectChaseMinUpDot = 0.9f;
inline constexpr float kDirectChaseNativeVertDelta = 2.0f;
inline constexpr float kDirectChaseMaxRampVertDelta = 6.0f;
inline constexpr float kDirectChaseMaxRampSlope = 0.65f;
inline constexpr float kDirectChaseMinHorizForRamp = 0.5f;
inline constexpr float kDirectGroundProbeUp = 1.2f;
inline constexpr float kDirectGroundProbeDown = 2.7f;
inline constexpr float kDirectGroundMaxDrop = -1.1f;
inline constexpr float kDirectGroundMaxRise = 0.85f;

inline bool should_allow_direct_chase(float horiz_dist, float vert_delta, float up_dot) {
    if (!std::isfinite(horiz_dist) || !std::isfinite(vert_delta) || !std::isfinite(up_dot)) return false;
    if (up_dot <= kDirectChaseMinUpDot) return false;
    const float abs_v = std::fabs(vert_delta);
    if (abs_v < kDirectChaseNativeVertDelta) return true;
    if (abs_v >= kDirectChaseMaxRampVertDelta) return false;
    if (horiz_dist < kDirectChaseMinHorizForRamp) return false;
    return (abs_v / horiz_dist) <= kDirectChaseMaxRampSlope;
}

inline bool is_direct_ground_offset_walkable(float hit_offset_along_up) {
    return std::isfinite(hit_offset_along_up) && hit_offset_along_up >= kDirectGroundMaxDrop &&
           hit_offset_along_up <= kDirectGroundMaxRise;
}

// Normalizes PathNode lookup names from MapData::PathConnectionStruct.
// Android's basename helper checks `slash_idx > 0` instead of `>= 0`, which works for campaign
// paths like "/paths/nodes/PathNode9_71" but leaves a leading '/' on iPad Survival root-level
// paths like "/dspathnode_38", causing PathFinder::findNode() to miss every connection.
inline std::string_view normalize_path_node_lookup_name(std::string_view name) {
    const std::size_t slash = name.rfind('/');
    if (slash == std::string_view::npos) return name;
    return name.substr(slash + 1u);
}

// Tracks how long each Necromorph has stayed in ActionWander during Survival Mode so enemies
// (especially Brutes after a failed CHARGE) briefly clear obstacles (~2.5 s) and then retry
// CHASE_PLAYER instead of wandering away forever while out of direct swept line-of-sight.
class WanderRetryTracker {
public:
    static constexpr std::uint64_t kRetryAfterFirstCheckMs = 1500u;  // +1.0 s initial timer -> ~2.0..3.0 s total
    static constexpr std::uint64_t kStaleGapMs = 2500u;
    static constexpr std::size_t kPruneThreshold = 32u;

    void clear() { entries_.clear(); }

    bool should_retry(std::uint32_t owner, std::uint64_t now_ms) {
        if (entries_.size() > kPruneThreshold) {
            for (auto it = entries_.begin(); it != entries_.end();) {
                if (now_ms < it->second.last_ms || now_ms - it->second.last_ms > kStaleGapMs) {
                    it = entries_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        auto it = entries_.find(owner);
        if (it == entries_.end() || now_ms < it->second.last_ms || now_ms - it->second.last_ms > kStaleGapMs) {
            entries_[owner] = Entry{now_ms, now_ms};
            return false;
        }
        it->second.last_ms = now_ms;
        if (now_ms - it->second.first_ms >= kRetryAfterFirstCheckMs) {
            entries_.erase(it);
            return true;
        }
        return false;
    }

private:
    struct Entry {
        std::uint64_t first_ms = 0;
        std::uint64_t last_ms = 0;
    };

    std::unordered_map<std::uint32_t, Entry> entries_;
};

inline std::vector<bool> find_upper_twin_nodes(
    const std::vector<PathNodePos>& nodes,
    const std::vector<std::pair<std::size_t, std::size_t>>& edges = {}) {
    std::vector<bool> upper(nodes.size(), false);
    const float max_h_sq = kUpperTwinMaxHorizDist * kUpperTwinMaxHorizDist;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        for (std::size_t j = 0; j < nodes.size(); ++j) {
            if (i == j) continue;
            const float dy = nodes[i].y - nodes[j].y;
            if (dy < kUpperTwinMinVertGap) continue;
            const float dx = nodes[i].x - nodes[j].x;
            const float dz = nodes[i].z - nodes[j].z;
            if (dx * dx + dz * dz <= max_h_sq) {
                upper[i] = true;
                break;
            }
        }
    }
    if (!edges.empty()) {
        std::vector<std::vector<std::size_t>> adj(nodes.size());
        for (const auto& [u, v] : edges) {
            if (u < nodes.size() && v < nodes.size() && u != v) {
                adj[u].push_back(v);
                adj[v].push_back(u);
            }
        }
        std::vector<std::size_t> stack;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (upper[i]) stack.push_back(i);
        }
        while (!stack.empty()) {
            const std::size_t cur = stack.back();
            stack.pop_back();
            for (const std::size_t nxt : adj[cur]) {
                if (!upper[nxt]) {
                    upper[nxt] = true;
                    stack.push_back(nxt);
                }
            }
        }
    }
    return upper;
}

// Miner Threat's Lurkers spawn clinging to the tunnel ceiling, and the arena has a path layer for them
// up there. Its nodes are placed slightly above the ceiling surface, so the game takes them for floor
// (up = +Y) and a ceiling Lurker, which only accepts nodes sharing its own up direction, never finds a
// path: it idles or flails its tentacles at the spawn point. These help relabel that layer as ceiling.
inline constexpr float kCeilingMaxUpY = -0.85f;
inline constexpr float kCeilingProbeBelow = 0.5f;    // look for the surface from this far below the node
inline constexpr float kCeilingProbeRange = 0.75f;    // ...and this far either way
inline constexpr float kPathNodeSurfaceGap = 0.25f;   // how far the game keeps nodes off their surface

inline bool clings_to_ceiling(float up_y) { return std::isfinite(up_y) && up_y <= kCeilingMaxUpY; }

// A ceiling Lurker spawns level with the ceiling surface and only sinks to its walking height once it
// moves. Until then the ceiling itself blocks its view of the arena below.
inline constexpr float kCeilingEmbeddedGap = 0.1f;
inline constexpr float kLurkerRestGap = 0.13f;  // its own resting height; any other gets corrected by the game
inline bool is_embedded_in_ceiling(float pos_y, float surface_y) {
    return std::isfinite(pos_y) && std::isfinite(surface_y) && pos_y > surface_y - kCeilingEmbeddedGap;
}

// Arenas with real stacked floors also have nodes above other nodes, so nearly the whole layer must turn
// out to be ceiling. A few nodes at ramp ends sit just past the edge of the ceiling and find none.
inline bool is_ceiling_layer(std::size_t confirmed, std::size_t layer_size) {
    return layer_size > 0 && confirmed * 10 >= layer_size * 9;
}

// Moves a node from the top of the surface it was built on to the underside.
struct FlippedPathNode {
    PathNodePos pos;
    PathNodePos up;
};
inline FlippedPathNode mirror_node_through_surface(const PathNodePos& pos, const PathNodePos& up) {
    constexpr float kShift = 2.0f * kPathNodeSurfaceGap;
    return {{pos.x - up.x * kShift, pos.y - up.y * kShift, pos.z - up.z * kShift}, {-up.x, -up.y, -up.z}};
}

// A charge moves its enemy by writing the position directly and leaves it to physics to push the body
// back out of walls and railings. ActionCharge::update ends by making an enemy in stasis immovable, so
// a slowed Brute crept through railings and out over the void, and was thrown back once stasis ended.
inline constexpr std::uint32_t kObjectFlagStasis = 0x20000u;

inline bool should_keep_charge_solid(bool survival_active, std::uint32_t object_flags) {
    return survival_active && (object_flags & kObjectFlagStasis) != 0u;
}

// Survival spawn-zone distance tiering: prefers a brisk combat band (7..22 m) inside each zone's
// authored [range_min, range_max] so large arenas like Miner Threat (82 m span, rmax=99 m) do not
// routinely spawn enemies 30+ m away while still falling back cleanly when nearby zones are busy.
inline constexpr float kPreferredMinSpawnDist = 7.0f;
inline constexpr float kPreferredMaxSpawnDist = 22.0f;
inline constexpr float kFallbackMinSpawnDist = 2.5f;

enum class SpawnPoolTier {
    PreferredInRange = 0,
    InRange = 1,
    FarFallback = 2,
    AnyFallback = 3,
};

inline SpawnPoolTier classify_spawn_distance(float dist, float range_min, float range_max) {
    if (dist >= range_min && dist <= range_max) {
        const float pref_min = std::max(range_min, kPreferredMinSpawnDist);
        const float pref_max = std::min(range_max, kPreferredMaxSpawnDist);
        if (pref_min <= pref_max && dist >= pref_min && dist <= pref_max) {
            return SpawnPoolTier::PreferredInRange;
        }
        return SpawnPoolTier::InRange;
    }
    if (dist >= kFallbackMinSpawnDist) return SpawnPoolTier::FarFallback;
    return SpawnPoolTier::AnyFallback;
}

// When no spawn zone falls in the preferred 7..22 m combat band, restrict fallback picks to
// zones within `slack` meters of the closest candidate so large arenas do not randomly pick
// 60+ m far-wall spawners. Candidates closer than `min_dist` are ignored while a farther one exists, so
// standing beside a spawn zone (Miner Threat's start is 1.5 m from one) does not pick it every time.
inline constexpr float kFallbackNearestSlackMeters = 8.0f;

inline std::vector<std::size_t> select_nearest_band_indices(const std::vector<float>& distances,
                                                            float slack = kFallbackNearestSlackMeters,
                                                            float min_dist = 0.0f) {
    std::vector<std::size_t> out;
    if (distances.empty()) return out;
    const bool any_far_enough =
        std::any_of(distances.begin(), distances.end(), [&](float d) { return d >= min_dist; });
    const float nearest_allowed = any_far_enough ? min_dist : 0.0f;
    float best = std::numeric_limits<float>::max();
    for (float d : distances) {
        if (d >= nearest_allowed && d < best) best = d;
    }
    const float limit = best + std::max(0.0f, slack);
    for (std::size_t i = 0; i < distances.size(); ++i) {
        if (distances[i] >= nearest_allowed && distances[i] <= limit) out.push_back(i);
    }
    return out;
}

// Chooses which fallback tier to spawn from, given the zone distances in each. The order is InRange,
// FarFallback, AnyFallback, but a tier whose zones are all closer than `min_dist` is passed over while a
// later one has a farther zone. The Boom Room's zones only count as in range within 20 m, so the sole
// idle one could be 1 m from the player with others waiting at 21 m and beyond.
inline SpawnPoolTier select_fallback_tier(const std::vector<float>& in_range, const std::vector<float>& far_fallback,
                                          const std::vector<float>& any_fallback,
                                          float min_dist = kPreferredMinSpawnDist) {
    const auto far_enough = [&](const std::vector<float>& tier) {
        return std::any_of(tier.begin(), tier.end(), [&](float d) { return d >= min_dist; });
    };
    if (far_enough(in_range)) return SpawnPoolTier::InRange;
    if (far_enough(far_fallback)) return SpawnPoolTier::FarFallback;
    if (far_enough(any_fallback)) return SpawnPoolTier::AnyFallback;
    if (!in_range.empty()) return SpawnPoolTier::InRange;
    return far_fallback.empty() ? SpawnPoolTier::AnyFallback : SpawnPoolTier::FarFallback;
}

// A zone stays busy for several seconds after a spawn, so all the farther ones can be in use at once. The
// wave then waits for one of them instead of spawning beside the player, unless no enemies are left alive.
inline bool should_wait_for_farther_zone(float nearest_pick_dist, bool farther_zone_busy, int alive_enemies,
                                         float min_dist = kPreferredMinSpawnDist) {
    return nearest_pick_dist < min_dist && farther_zone_busy && alive_enemies > 0;
}

// Functions of the game, to tell which of them made a call by its return address.
class CodeRanges {
public:
    void add(std::uint32_t begin, std::uint32_t size) { ranges_.push_back({begin, size}); }
    bool contains(std::uint32_t address) const {
        for (const auto& [begin, size] : ranges_) {
            if (address - begin < size) return true;
        }
        return false;
    }
    bool empty() const { return ranges_.empty(); }

private:
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges_;
};

inline constexpr int kMaxItemsOnGround = 10;

// What a Survival run gives to the Story of its save slot.
struct Rewards {
    int credits = 0;
    int nodes = 0;  // Power Nodes picked up; every Brute drops one
    bool empty() const { return credits <= 0 && nodes <= 0; }
};

inline std::string story_rewards_message(const Rewards& r) {
    const std::string credits = "+" + std::to_string(r.credits) + " CR", nodes = "+" + std::to_string(r.nodes);
    if (r.empty()) return {};
    if (r.nodes <= 0) return "SURVIVAL CREDITS RECEIVED: " + credits;
    if (r.credits <= 0) return "SURVIVAL POWER NODES RECEIVED: " + nodes;
    return "SURVIVAL REWARDS RECEIVED: " + credits + ", " + nodes + (r.nodes == 1 ? " POWER NODE" : " POWER NODES");
}

// Tracks whether a slot's banked Survival rewards are in the Story hero's inventory but not saved yet. The bank
// may only be emptied by a save that contains them. Restarting puts the saved inventory back, so they are due again.
class StoryPayout {
public:
    bool due() const { return !settled_; }
    void settle_without_payment() { settled_ = true; }
    void paid(int slot, const Rewards& amount) {
        settled_ = true;
        slot_ = slot;
        unsaved_ = amount;
    }
    // A level load, or the game replacing the hero's inventory with the saved one.
    void inventory_replaced() { *this = {}; }
    // The hero was saved: returns what is now in the save (empty if nothing) and stops tracking it.
    Rewards saved() { return std::exchange(unsaved_, {}); }
    int slot() const { return slot_; }

private:
    bool settled_ = false;
    int slot_ = -1;
    Rewards unsaved_;
};

// Per-kill time bonus in milliseconds for 5 Minutes to Kill (EA iPad Tweaks / GameObject::GetObjectSurvivalTimePlus).
inline constexpr int kTimedKillBonusSwarmMs = 500;
inline constexpr int kTimedKillBonusStandardMs = 1000;
inline constexpr int kTimedKillBonusEnhancedMs = 2000;
inline constexpr int kTimedKillBonusUberLurkerMs = 4000;
inline constexpr int kTimedKillBonusPregnantMs = 5000;
inline constexpr int kTimedKillBonusUberPregnantMs = 10000;
inline constexpr int kTimedKillBonusBruteMs = 90000;
inline constexpr int kTimedKillBonusUberBruteMs = 120000;

inline constexpr int kill_time_bonus_ms(EnemyKind kind) {
    switch (kind) {
    case EnemyKind::Boss:
    case EnemyKind::Brute:
        return kTimedKillBonusBruteMs;
    case EnemyKind::UberBrute:
        return kTimedKillBonusUberBruteMs;
    case EnemyKind::Exploder:
    case EnemyKind::Slasher:
    case EnemyKind::SlasherAlt:
        return kTimedKillBonusStandardMs;
    case EnemyKind::UberExploder:
    case EnemyKind::Lurker:
    case EnemyKind::UberSlasher:
        return kTimedKillBonusEnhancedMs;
    case EnemyKind::UberLurker:
        return kTimedKillBonusUberLurkerMs;
    case EnemyKind::Pregnant:
        return kTimedKillBonusPregnantMs;
    case EnemyKind::UberPregnant:
        return kTimedKillBonusUberPregnantMs;
    case EnemyKind::Swarm:
        return kTimedKillBonusSwarmMs;
    case EnemyKind::Unknown:
    default:
        return kTimedKillBonusStandardMs;
    }
}

// Points per kill (iPad GameObject::GetObjectSurvivalScore).
inline constexpr int kill_score(EnemyKind kind) {
    switch (kind) {
    case EnemyKind::Boss:
        return 1000;
    case EnemyKind::Brute:
        return 5000;
    case EnemyKind::UberBrute:
        return 10000;
    case EnemyKind::Exploder:
    case EnemyKind::Slasher:
    case EnemyKind::SlasherAlt:
        return 150;
    case EnemyKind::UberExploder:
    case EnemyKind::UberSlasher:
        return 300;
    case EnemyKind::Lurker:
        return 200;
    case EnemyKind::UberLurker:
        return 400;
    case EnemyKind::Pregnant:
        return 500;
    case EnemyKind::UberPregnant:
        return 1000;
    case EnemyKind::Swarm:
        return 50;
    case EnemyKind::Unknown:
    default:
        return 1;
    }
}

// HitEvent::m_type, named after the HitEvent::init* functions that set it.
enum class DamageType : std::uint32_t {
    Weapon = 2u,
    Amputation = 3u,
    Explosion = 4u,
    Stasis = 5u,
    Stomp = 6u,
    Cut = 7u,
};
inline constexpr int kNoHitId = -1;

// Whether damage to a Necromorph adds to the combo (iPad GameObjectNecromorph::OnDamageReceived). A shot or blast can
// damage the same enemy several times under one hit ID and counts once. Damage without an ID does not count, except
// for amputations, stasis, stomps and melee, which always do.
inline constexpr bool hit_adds_to_combo(DamageType type, int hit_id, int last_hit_id_on_target) {
    switch (type) {
    case DamageType::Amputation:
    case DamageType::Stasis:
    case DamageType::Stomp:
    case DamageType::Cut:
        return true;
    default:
        return hit_id != kNoHitId && hit_id != last_hit_id_on_target;
    }
}

inline std::string format_time_bonus(int bonus_ms) {
    if (bonus_ms <= 0) return {};
    char buf[24];
    if (bonus_ms % 1000 == 0) {
        std::snprintf(buf, sizeof buf, "+%ds", bonus_ms / 1000);
    } else {
        std::snprintf(buf, sizeof buf, "+%.1fs", double(bonus_ms) / 1000.0);
    }
    return buf;
}

struct ChapterInfo {
    int number;            // 1..12
    const char* level_id;  // "01_gov_01".."06_titan_reactor_01"
    const char* title;     // Chapter display name
    const char* thumbnail; // checkpoints.m3g image path
};

inline constexpr std::array<ChapterInfo, 12> kChapters = {{
    {1, "01_gov_01", "Honorable Intentions", "checkpoints/01_gov_01.tif"},
    {2, "01_gov_02", "Exit Wounds", "checkpoints/01_gov_02.tif"},
    {3, "01_gov_03", "Willing Accomplice", "checkpoints/01_gov_03.tif"},
    {4, "02_mines_01", "Identity Crisis", "checkpoints/02_mines_01.tif"},
    {5, "02_mines_02", "Leaving Traces", "checkpoints/02_mines_02.tif"},
    {6, "03_water_01", "Lumbering Beast", "checkpoints/03_water_01.tif"},
    {7, "03_water_02", "Bounds and Leaps", "checkpoints/03_water_02.tif"},
    {8, "04_food_01", "Encroachment", "checkpoints/04_food_01.tif"},
    {9, "04_food_02", "Trading Up", "checkpoints/04_food_02.tif"},
    {10, "05_tube_01", "Reversal", "checkpoints/05_tube_01.tif"},
    {11, "06_titan_01", "Acute Psychosis", "checkpoints/06_titan_01.tif"},
    {12, "06_titan_reactor_01", "Yesterday's Problem", "checkpoints/06_titan_reactor_01.tif"},
}};

// Returns how many chapters (0..12) are unlocked for a save profile.
// Matches EA's iPad ChapterSelectPanel: an empty (inactive) save slot locks all 12 chapters;
// a completed profile unlocks all 12; otherwise chapters up to current_level_id are unlocked.
inline int unlocked_chapter_count(std::string_view current_level_id, bool game_completed,
                                  bool profile_active = true) {
    if (!profile_active) return 0;
    if (game_completed) return int(kChapters.size());
    for (const auto& ch : kChapters) {
        if (current_level_id == ch.level_id) return ch.number;
    }
    // Map intermediate tram levels to the chapter that precedes them.
    if (current_level_id == "01_gov_04") return 3;
    if (current_level_id == "02_mines_03") return 5;
    if (current_level_id == "03_water_03") return 7;
    if (current_level_id == "04_food_03") return 9;
    if (current_level_id == "05_tube_03") return 10;
    return 1;
}

struct ArenaInfo {
    int number;            // 1..4
    const char* level_id;  // "survival_01".."survival_04"
    const char* map_file;  // "01_survival.scene.sb".."04_survival.scene.sb"
    const char* title;     // Display name
    const char* env_desc;  // Short environment subtitle
    const char* thumbnail; // iPad checkpoints.m3g image path
};

inline constexpr std::array<ArenaInfo, 4> kArenas = {{
    {1, "survival_01", "01_survival.scene.sb", "Miner Threat", "Mining Deck",
     "checkpoints/07_survival_minerthreat_01.tif"},
    {2, "survival_02", "02_survival.scene.sb", "The Boom Room", "Exterior Hull",
     "checkpoints/07_survival_boomroom_01.tif"},
    {3, "survival_03", "03_survival.scene.sb", "Waterworks", "Water Plant",
     "checkpoints/07_survival_waterworks_01.tif"},
    {4, "survival_04", "04_survival.scene.sb", "No Pressure", "Exterior Deck",
     "checkpoints/07_survival_nopressure_01.tif"},
}};

// Retail 2-card/page pagination shared by Survival Level Select and Chapter Select.
inline constexpr int kCardsPerPage = 2;

inline constexpr int select_page_count(int total_items) {
    return total_items > 0 ? (total_items + kCardsPerPage - 1) / kCardsPerPage : 1;
}

inline constexpr int select_item_index(int page, int card_slot) {
    return page * kCardsPerPage + card_slot;
}

inline constexpr int kNoSelectItem = -1;

inline constexpr bool select_item_on_page(int item_idx, int page) {
    return item_idx >= 0 && page >= 0 && item_idx / kCardsPerPage == page;
}

// Selection after moving to `page`: keeps a selection already on the page, otherwise takes the first
// enabled card, or clears it when every card is locked so OK can never launch an off-screen item.
// `prefer_last` takes the last enabled card instead (stepping backwards through the cards).
inline constexpr int select_item_for_page(int current_item, int page, bool card0_enabled, bool card1_enabled,
                                          bool prefer_last = false) {
    if (select_item_on_page(current_item, page)) return current_item;
    if (prefer_last && card1_enabled) return select_item_index(page, 1);
    if (card0_enabled) return select_item_index(page, 0);
    if (card1_enabled) return select_item_index(page, 1);
    return kNoSelectItem;
}

inline const ArenaInfo* find_arena_by_number(int n) {
    if (n < 1 || n > int(kArenas.size())) return nullptr;
    return &kArenas[std::size_t(n - 1)];
}

inline const ArenaInfo* find_arena_by_id(std::string_view id) {
    for (const auto& a : kArenas) {
        if (id == a.level_id) return &a;
    }
    return nullptr;
}

inline const ArenaInfo* find_arena_by_map(std::string_view map_file) {
    for (const auto& a : kArenas) {
        if (map_file == a.map_file) return &a;
    }
    return nullptr;
}

// Returns true for campaign level/checkpoint saves that must never be overwritten during Survival Mode.
inline bool is_campaign_save_filename(std::string_view path) {
    std::string low;
    low.reserve(path.size());
    for (char ch : path) low.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
    return low.ends_with("_levelsave.sb") || low.ends_with("_checkpointsave.sb");
}

inline std::string format_time(std::uint64_t elapsed_ms) {
    const std::uint64_t total_sec = elapsed_ms / 1000u;
    const std::uint64_t mins = total_sec / 60u;
    const std::uint64_t secs = total_sec % 60u;
    char buf[24];
    std::snprintf(buf, sizeof buf, "%02llu:%02llu", static_cast<unsigned long long>(mins),
                  static_cast<unsigned long long>(secs));
    return buf;
}

// The numbers of the results page, which count up one after another (iPad EndlessSurvivalResults and TimedSurvivalResults).
class ResultsCount {
public:
    static constexpr int kWaitMs = 1000;   // before the first
    static constexpr int kCountMs = 3000;  // for each, or less: the slowest is one in 300 ms
    static constexpr double kSlowest = 1.0 / 300.0;
    enum class Format { number, time, none };
    struct Line {
        const char* entity;
        std::int64_t value;  // milliseconds for a time
        bool counts = true;  // the best results are there at once
        Format format = Format::number;
        std::string text{};
    };

    void start(std::vector<Line> lines) {
        *this = {};
        lines_ = std::move(lines);
        running_ = !lines_.empty();
    }
    void stop() { running_ = false; }
    bool running() const { return running_; }
    bool counting() const { return running_ && started_; }  // the sound goes on

    // `show` gets each line whose text is new. True when the last one is done.
    template <class Show>
    bool tick(int ms, Show&& show) {
        if (!running_ || ms <= 0) return false;
        if (!started_) {
            waited_ += ms;
            started_ = waited_ >= kWaitMs;
            return false;
        }
        Line& line = lines_[at_];
        const double target = double(line.value), rate = std::max(target / kCountMs, kSlowest);
        shown_ = line.counts ? std::min(target, shown_ + rate * ms) : target;
        const bool reached = shown_ >= target;
        put(line, reached ? line.value : std::int64_t(shown_), show);
        return reached && next();
    }
    template <class Show>
    bool finish(Show&& show) {
        if (!running_) return false;
        do put(lines_[at_], lines_[at_].value, show);
        while (!next());
        return true;
    }

private:
    template <class Show>
    static void put(Line& line, std::int64_t value, Show&& show) {
        std::string text = line.format == Format::none   ? "----"
                           : line.format == Format::time ? format_time(std::uint64_t(value))
                                                         : std::to_string(value);
        if (text == line.text) return;
        line.text = std::move(text);
        show(line);
    }
    bool next() {
        shown_ = 0;
        running_ = ++at_ < lines_.size();
        return !running_;
    }

    std::vector<Line> lines_;
    std::size_t at_ = 0;
    int waited_ = 0;
    double shown_ = 0;
    bool running_ = false, started_ = false;
};

// Best results are kept for each save slot, 0 to 2 (survival_save.h). v1.4 had one set for all slots in port_settings.ini,
// under keys without a slot; those are no longer read.
constexpr int kSaveSlots = 3;
inline std::string best_key(const char* metric, int arena, bool timed) {
    return std::string(timed ? "timed_" : "endless_") + metric + "_0" + std::to_string(arena);
}
// An arena started without a slot, with --survival or /survival_N, counts for the first one.
constexpr int slot_for_bests(int slot) { return slot >= 0 && slot < kSaveSlots ? slot : 0; }

struct SpawnZoneSpec {
    std::string actor_name;
    std::string team_name;
    std::string wave_name;
    std::string spawn_type;
    float range_min = 0.0f;
    float range_max = 99.0f;
    int priority = 1;
};

struct WaveSpec {
    std::string actor_name;
    std::string team_name;
    std::string spawner_label;  // e.g. "slashers", "brutes", "uberslashers", "wave1"
    int activate_delay_ms = 0;
    int initial_spawn_delay_ms = 5000;
    int spawn_time_decay_ms = 500;
    int min_spawn_time_ms = 1000;
    std::vector<std::size_t> zone_indices;
};

struct ScenePlan {
    std::vector<SpawnZoneSpec> zones;
    std::vector<WaveSpec> waves;

    bool valid() const { return !waves.empty() && !zones.empty(); }
};

namespace detail {

template <class T>
inline T read_le(const std::uint8_t* p) {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

template <class T>
inline void write_le(std::uint8_t* p, T v) {
    std::memcpy(p, &v, sizeof(T));
}

}  // namespace detail

// Parses a survival .scene.sb database and extracts all DSSurvivalComponent waves and
// DSSpawnComponent zones, linking each wave to its spawn zones by DSTeamComponent.Name
// (with WaveName fallback if a map omits team tags).
inline bool parse_survival_scene(const std::vector<std::uint8_t>& file_bytes, ScenePlan& out) {
    out = ScenePlan{};
    sbin::Database db;
    if (!db.parse(file_bytes)) return false;

    const int s_actor = db.find_struct("actor");
    const int s_surv = db.find_struct("DSSurvivalComponent");
    const int s_spawn = db.find_struct("DSSpawnComponent");
    const int s_team = db.find_struct("DSTeamComponent");
    if (s_actor < 0 || s_surv < 0 || s_spawn < 0) return false;

    const int o_actor_name = db.field_offset(s_actor, "name");
    const int o_actor_comps = db.field_offset(s_actor, "components");
    if (o_actor_name < 0 || o_actor_comps < 0) return false;

    const int o_act_delay = db.field_offset(s_surv, "ActivateDelay");
    const int o_init_delay = db.field_offset(s_surv, "InitialSpawnDelay");
    const int o_decay = db.field_offset(s_surv, "SpawnTimeDecay");
    const int o_min_time = db.field_offset(s_surv, "MinSpawnTime");
    const int o_spawner_name = db.field_offset(s_surv, "SpawnerName");

    const int o_spawn_type = db.field_offset(s_spawn, "SpawnType");
    const int o_range_max = db.field_offset(s_spawn, "FromPlayerRangeMax");
    const int o_range_min = db.field_offset(s_spawn, "FromPlayerRangeMin");
    const int o_wave_name = db.field_offset(s_spawn, "WaveName");
    const int o_priority = db.field_offset(s_spawn, "Priority");

    const int o_team_name = s_team >= 0 ? db.field_offset(s_team, "Name") : -1;

    for (std::size_t idx = 0; idx < db.object_count(); ++idx) {
        if (db.kind(idx) != 0 || int(db.struct_of(idx)) != s_actor) continue;
        const std::uint8_t* ab = db.body(idx);
        if (!ab) continue;
        const std::string actor_name = db.string(detail::read_le<std::uint16_t>(ab + o_actor_name));
        const std::int32_t comps_ref = detail::read_le<std::int32_t>(ab + o_actor_comps);
        if (comps_ref < 0 || std::size_t(comps_ref) >= db.object_count()) continue;
        if (db.kind(std::size_t(comps_ref)) != 2 || db.array_elem_type(std::size_t(comps_ref)) != 15) continue;

        const std::uint32_t count = db.array_count(std::size_t(comps_ref));
        const std::uint8_t* arr = db.body(std::size_t(comps_ref));
        if (!arr) continue;

        std::string team_name;
        bool has_surv = false;
        WaveSpec wave;
        bool has_spawn = false;
        SpawnZoneSpec zone;

        for (std::uint32_t k = 0; k < count; ++k) {
            const std::int32_t cref = detail::read_le<std::int32_t>(arr + k * 4u);
            if (cref < 0 || std::size_t(cref) >= db.object_count()) continue;
            if (db.kind(std::size_t(cref)) != 0) continue;
            const int csi = int(db.struct_of(std::size_t(cref)));
            const std::uint8_t* cb = db.body(std::size_t(cref));
            if (!cb) continue;

            if (csi == s_team && o_team_name >= 0) {
                team_name = db.string(detail::read_le<std::uint16_t>(cb + o_team_name));
            } else if (csi == s_surv) {
                has_surv = true;
                wave.actor_name = actor_name;
                if (o_act_delay >= 0) wave.activate_delay_ms = std::max(0, detail::read_le<std::int32_t>(cb + o_act_delay));
                if (o_init_delay >= 0)
                    wave.initial_spawn_delay_ms = std::max(250, detail::read_le<std::int32_t>(cb + o_init_delay));
                if (o_decay >= 0) wave.spawn_time_decay_ms = std::max(0, detail::read_le<std::int32_t>(cb + o_decay));
                if (o_min_time >= 0)
                    wave.min_spawn_time_ms = std::max(250, detail::read_le<std::int32_t>(cb + o_min_time));
                if (o_spawner_name >= 0)
                    wave.spawner_label = db.string(detail::read_le<std::uint16_t>(cb + o_spawner_name));
            } else if (csi == s_spawn) {
                has_spawn = true;
                zone.actor_name = actor_name;
                if (o_spawn_type >= 0) zone.spawn_type = db.string(detail::read_le<std::uint16_t>(cb + o_spawn_type));
                if (o_range_min >= 0) zone.range_min = detail::read_le<float>(cb + o_range_min);
                if (o_range_max >= 0) zone.range_max = detail::read_le<float>(cb + o_range_max);
                if (o_wave_name >= 0) zone.wave_name = db.string(detail::read_le<std::uint16_t>(cb + o_wave_name));
                if (o_priority >= 0) zone.priority = detail::read_le<std::int32_t>(cb + o_priority);
            }
        }

        if (has_surv) {
            wave.team_name = team_name;
            out.waves.push_back(std::move(wave));
        }
        if (has_spawn && !zone.actor_name.empty()) {
            zone.team_name = team_name;
            out.zones.push_back(std::move(zone));
        }
    }

    if (out.waves.empty() || out.zones.empty()) return false;

    std::stable_sort(out.waves.begin(), out.waves.end(),
                     [](const WaveSpec& a, const WaveSpec& b) { return a.activate_delay_ms < b.activate_delay_ms; });

    for (auto& w : out.waves) {
        if (!w.team_name.empty()) {
            for (std::size_t zi = 0; zi < out.zones.size(); ++zi) {
                if (out.zones[zi].team_name == w.team_name) w.zone_indices.push_back(zi);
            }
        }
        if (w.zone_indices.empty() && !w.actor_name.empty()) {
            for (std::size_t zi = 0; zi < out.zones.size(); ++zi) {
                if (out.zones[zi].wave_name == w.actor_name) w.zone_indices.push_back(zi);
            }
        }
    }

    return out.valid();
}

// Rewrites Level.Type from "survival" to "map" in iPad's published/data/level_index.sb so
// Android's GameWorld::initLevel constructs GameModeMap cleanly without touching story chapters.
inline bool patch_level_index_for_survival(const std::vector<std::uint8_t>& ipad_level_index,
                                           std::vector<std::uint8_t>& out, int* patched_count = nullptr) {
    out.clear();
    if (patched_count) *patched_count = 0;
    sbin::Database db;
    if (!db.parse(ipad_level_index)) return false;

    const int s_level = db.find_struct("Level");
    if (s_level < 0) return false;
    const int o_type = db.field_offset(s_level, "Type");
    if (o_type < 0) return false;

    const std::uint16_t map_str = db.find_string("map");
    if (map_str == 0) return false;

    int count = 0;
    for (std::size_t idx = 0; idx < db.object_count(); ++idx) {
        if (db.kind(idx) != 2 || db.array_elem_type(idx) != 16 || int(db.array_struct(idx)) != s_level) continue;
        const std::uint32_t n = db.array_count(idx);
        const std::uint32_t stride = db.array_stride(idx);
        std::uint8_t* base = db.body(idx);
        if (!base || stride == 0) continue;
        for (std::uint32_t k = 0; k < n; ++k) {
            std::uint8_t* rec = base + std::size_t(k) * stride;
            const std::uint16_t cur = detail::read_le<std::uint16_t>(rec + o_type);
            if (db.string(cur) == "survival") {
                detail::write_le<std::uint16_t>(rec + o_type, map_str);
                ++count;
            }
        }
    }
    if (count == 0) return false;
    out = db.serialize();
    if (patched_count) *patched_count = count;
    return !out.empty();
}

// Layout geometry for Android-only UI_PLAY (2-option Story / Chapter Select using native UI_BUTTON_STRETCH bars).
inline constexpr float kAndroidPlayBarLeftX = -176.0f;
inline constexpr float kAndroidPlayBarRightX = 182.0f;
inline constexpr float kAndroidPlayStoryTopY = -58.0f;
inline constexpr float kAndroidPlayStoryBottomY = -13.0f;
inline constexpr float kAndroidPlayChapterTopY = -2.0f;
inline constexpr float kAndroidPlayChapterBottomY = 43.0f;
inline constexpr float kAndroidPlayBarAnchor = 0.5f;

// Rewrites UI_PLAY in Android's layouts.xml.sb into a 2-option Story / Chapter Select menu using
// Android's existing UI_BUTTON_STRETCH artwork, removing the iPad-only Endless/Timed tiles without
// touching UI_PLAY2 or any other layout.
inline bool patch_android_play_layout(sbin::Database& db) {
    const int s_layout = db.find_struct("Layout");
    const int s_entity = db.find_struct("Entity");
    const int s_vertex = db.find_struct("Vertex");
    if (s_layout < 0 || s_entity < 0 || s_vertex < 0) return false;

    const int o_id = db.field_offset(s_layout, "layoutId");
    const int o_ents = db.field_offset(s_layout, "entities");
    const int o_name = db.field_offset(s_entity, "entityName");
    const int o_lay = db.field_offset(s_entity, "layout");
    const int o_verts = db.field_offset(s_entity, "vertices");
    const int o_x = db.field_offset(s_vertex, "x");
    const int o_y = db.field_offset(s_vertex, "y");
    const int o_ax = db.field_offset(s_vertex, "anchorx");
    const int o_ay = db.field_offset(s_vertex, "anchory");
    if (o_id < 0 || o_ents < 0 || o_name < 0 || o_lay < 0 || o_verts < 0 || o_x < 0 || o_y < 0 || o_ax < 0 || o_ay < 0)
        return false;

    const int esize = db.struct_size(s_entity);
    const std::uint16_t ui_play_str = db.find_string("UI_PLAY");
    if (ui_play_str == 0 || esize <= 0) return false;

    std::size_t play_idx = db.object_count();
    for (std::size_t i = 0; i < db.object_count(); ++i) {
        if (db.kind(i) == 0 && int(db.struct_of(i)) == s_layout &&
            detail::read_le<std::uint16_t>(db.body(i) + o_id) == ui_play_str) {
            play_idx = i;
            break;
        }
    }
    if (play_idx >= db.object_count()) return false;

    const std::int32_t ents_ref = detail::read_le<std::int32_t>(db.body(play_idx) + o_ents);
    if (ents_ref < 0 || std::size_t(ents_ref) >= db.object_count()) return false;
    const std::size_t ents_arr = std::size_t(ents_ref);
    if (db.kind(ents_arr) != 2 || db.array_elem_type(ents_arr) != 16 || int(db.array_struct(ents_arr)) != s_entity)
        return false;

    const std::uint16_t stretch_lay_str = db.add_string("UI_BUTTON_STRETCH");
    const std::uint32_t n = db.array_count(ents_arr);
    const std::vector<std::uint8_t> orig(db.body(ents_arr), db.body(ents_arr) + std::size_t(n) * std::size_t(esize));
    std::vector<std::uint8_t> kept;
    kept.reserve(orig.size());

    auto make_rect_verts = [&](std::int32_t tmpl_ref, float x0, float y0, float x1, float y1) -> std::int32_t {
        if (tmpl_ref < 0 || std::size_t(tmpl_ref) >= db.object_count()) return tmpl_ref;
        const std::size_t arr = std::size_t(tmpl_ref);
        const std::uint32_t vn = db.array_count(arr);
        const std::uint32_t vstride = db.array_stride(arr);
        if (vn < 2u || vstride == 0u) return tmpl_ref;
        std::vector<std::uint8_t> vd(db.body(arr), db.body(arr) + std::size_t(vn) * std::size_t(vstride));
        detail::write_le<float>(vd.data() + o_x, x0);
        detail::write_le<float>(vd.data() + o_y, y0);
        detail::write_le<float>(vd.data() + o_ax, kAndroidPlayBarAnchor);
        detail::write_le<float>(vd.data() + o_ay, kAndroidPlayBarAnchor);
        detail::write_le<float>(vd.data() + vstride + o_x, x1);
        detail::write_le<float>(vd.data() + vstride + o_y, y1);
        detail::write_le<float>(vd.data() + vstride + o_ax, kAndroidPlayBarAnchor);
        detail::write_le<float>(vd.data() + vstride + o_ay, kAndroidPlayBarAnchor);
        return std::int32_t(db.add_array(db.array_elem_type(arr), db.array_struct(arr), vn, vd));
    };

    bool patched_story = false;
    bool patched_chapter = false;
    std::uint32_t kept_count = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        std::vector<std::uint8_t> ent(orig.begin() + std::size_t(i) * std::size_t(esize),
                                      orig.begin() + std::size_t(i + 1u) * std::size_t(esize));
        const std::string ename = db.string(detail::read_le<std::uint16_t>(ent.data() + o_name));
        if (ename == "BTN_ENDLESS" || ename == "BTN_TIMED") {
            continue;
        }
        if (ename == "BTN_STORY") {
            detail::write_le<std::uint16_t>(ent.data() + o_lay, stretch_lay_str);
            const std::int32_t vref = detail::read_le<std::int32_t>(ent.data() + o_verts);
            detail::write_le<std::int32_t>(
                ent.data() + o_verts,
                make_rect_verts(vref, kAndroidPlayBarLeftX, kAndroidPlayStoryTopY, kAndroidPlayBarRightX,
                                kAndroidPlayStoryBottomY));
            patched_story = true;
        } else if (ename == "BTN_CHAPTER") {
            detail::write_le<std::uint16_t>(ent.data() + o_lay, stretch_lay_str);
            const std::int32_t vref = detail::read_le<std::int32_t>(ent.data() + o_verts);
            detail::write_le<std::int32_t>(
                ent.data() + o_verts,
                make_rect_verts(vref, kAndroidPlayBarLeftX, kAndroidPlayChapterTopY, kAndroidPlayBarRightX,
                                kAndroidPlayChapterBottomY));
            patched_chapter = true;
        }
        kept.insert(kept.end(), ent.begin(), ent.end());
        ++kept_count;
    }
    if (!patched_story || !patched_chapter) return false;

    db.add_array(16, std::uint16_t(s_entity), kept_count, kept);
    db.replace_with_last(ents_arr);
    return true;
}

// Retail 2-card centered geometry inside HEADER_MAIN (anchored at 0.5, 0.5 so every aspect ratio
// keeps both cards symmetrically centered inside the retail frame).
inline constexpr float kSurvCardW = 156.0f;
inline constexpr float kSurvCardH = 171.0f;
inline constexpr float kSurvCardGap = 14.0f;
inline constexpr float kSurvCardTopY = -85.0f;
inline constexpr float kSurvCard0LeftX = -(kSurvCardW + kSurvCardGap * 0.5f);  // -163
inline constexpr float kSurvCard0RightX = -kSurvCardGap * 0.5f;                // -7
inline constexpr float kSurvCard1LeftX = kSurvCardGap * 0.5f;                  // +7
inline constexpr float kSurvCard1RightX = kSurvCardW + kSurvCardGap * 0.5f;    // +163

inline constexpr float kChapCardW = 155.0f;
inline constexpr float kChapCardH = 143.0f;
inline constexpr float kChapCardGap = 14.0f;
inline constexpr float kChapCardTopY = -72.0f;
inline constexpr float kChapCard0LeftX = -(kChapCardW + kChapCardGap * 0.5f);  // -162
inline constexpr float kChapCard0RightX = -kChapCardGap * 0.5f;                // -7
inline constexpr float kChapCard1LeftX = kChapCardGap * 0.5f;                  // +7
inline constexpr float kChapCard1RightX = kChapCardW + kChapCardGap * 0.5f;    // +162

// Patches Android/iPad layouts.xml.sb so the retail UI_SURVIVAL_SELECT_ENDLESS,
// UI_SURVIVAL_SELECT_TIMED, and UI_CHAPTER_SELECT screens render 2 centered clickable cards
// (BTN_CARD_0 / BTN_CARD_1) directly inside their native WINDOW_CONTENT panes, fix card hit
// regions (BTN_REGION), hide placeholder icons, and name ICON_LOCK on chapter cards.
// `layout_width` is the screen width in layout units; below 454 the page arrows move inward to stay visible.
inline constexpr float kSelectArrowOuterX = 223.0f;
inline constexpr float kSelectArrowW = 35.0f;
inline constexpr float kSelectArrowEdgeMargin = 4.0f;

inline bool patch_retail_select_layouts(sbin::Database& db, float layout_width = 480.0f) {
    const float arrow_outer = std::min(kSelectArrowOuterX, layout_width * 0.5f - kSelectArrowEdgeMargin);
    const float arrow_inner = arrow_outer - kSelectArrowW;
    const int s_layout = db.find_struct("Layout");
    const int s_entity = db.find_struct("Entity");
    const int s_vertex = db.find_struct("Vertex");
    if (s_layout < 0 || s_entity < 0 || s_vertex < 0) return false;

    const int o_id = db.field_offset(s_layout, "layoutId");
    const int o_ents = db.field_offset(s_layout, "entities");
    const int o_name = db.field_offset(s_entity, "entityName");
    const int o_lay = db.field_offset(s_entity, "layout");
    const int o_img = db.field_offset(s_entity, "image");
    const int o_vis = db.field_offset(s_entity, "isVisible");
    const int o_verts = db.field_offset(s_entity, "vertices");
    const int o_x = db.field_offset(s_vertex, "x");
    const int o_y = db.field_offset(s_vertex, "y");
    const int o_ax = db.field_offset(s_vertex, "anchorx");
    const int o_ay = db.field_offset(s_vertex, "anchory");
    if (o_id < 0 || o_ents < 0 || o_name < 0 || o_lay < 0 || o_verts < 0 || o_x < 0 || o_y < 0 || o_ax < 0 || o_ay < 0)
        return false;

    const int esize = db.struct_size(s_entity);
    if (esize <= 0) return false;

    auto find_layout_ents = [&](const char* layout_name, std::size_t& ents_arr_out) -> bool {
        const std::uint16_t lid = db.find_string(layout_name);
        if (lid == 0) return false;
        for (std::size_t i = 0; i < db.object_count(); ++i) {
            if (db.kind(i) == 0 && int(db.struct_of(i)) == s_layout &&
                detail::read_le<std::uint16_t>(db.body(i) + o_id) == lid) {
                const std::int32_t eref = detail::read_le<std::int32_t>(db.body(i) + o_ents);
                if (eref < 0 || std::size_t(eref) >= db.object_count()) return false;
                const std::size_t arr = std::size_t(eref);
                if (db.kind(arr) != 2 || db.array_elem_type(arr) != 16 || int(db.array_struct(arr)) != s_entity)
                    return false;
                ents_arr_out = arr;
                return true;
            }
        }
        return false;
    };

    auto make_rect_verts = [&](std::int32_t tmpl_ref, float x0, float y0, float ax0, float ay0, float x1, float y1,
                               float ax1, float ay1) -> std::int32_t {
        if (tmpl_ref < 0 || std::size_t(tmpl_ref) >= db.object_count()) return tmpl_ref;
        const std::size_t arr = std::size_t(tmpl_ref);
        const std::uint32_t vn = db.array_count(arr);
        const std::uint32_t vstride = db.array_stride(arr);
        if (vn < 2u || vstride == 0u) return tmpl_ref;
        std::vector<std::uint8_t> vd(db.body(arr), db.body(arr) + std::size_t(vn) * std::size_t(vstride));
        detail::write_le<float>(vd.data() + o_x, x0);
        detail::write_le<float>(vd.data() + o_y, y0);
        detail::write_le<float>(vd.data() + o_ax, ax0);
        detail::write_le<float>(vd.data() + o_ay, ay0);
        detail::write_le<float>(vd.data() + vstride + o_x, x1);
        detail::write_le<float>(vd.data() + vstride + o_y, y1);
        detail::write_le<float>(vd.data() + vstride + o_ax, ax1);
        detail::write_le<float>(vd.data() + vstride + o_ay, ay1);
        return std::int32_t(db.add_array(db.array_elem_type(arr), db.array_struct(arr), vn, vd));
    };

    int patched = 0;

    // 1. Patch the 3 root Select layouts directly:
    //    - Replace SURVIVAL_*_WINDOW with a direct HEADER_MAIN (UI_HEADER_MAIN) so
    //      LayerMainMenu::setLayoutTitle renders the retail "//Level Select" / "//Chapter Select"
    //      header bar & frame and no ghost template card from WINDOW_CONTENT is drawn.
    //    - Rename BTN_ARROW_LEFT/RIGHT -> BTN_PAGE_LEFT/RIGHT so LayerMainMenu::onUpdateEvent does
    //      not disable/hide them every frame, and center-anchor them to HEADER_MAIN for widescreen.
    //    - Add two centered side-by-side card sublayouts (BTN_CARD_0, BTN_CARD_1) directly on the
    //      root layout so WidgetHandler::initLayout instantiates, draws, and hit-tests them.
    const std::uint16_t header_main_name = db.add_string("HEADER_MAIN");
    const std::uint16_t header_main_lay = db.add_string("UI_HEADER_MAIN");
    const std::uint16_t page_left_name = db.add_string("BTN_PAGE_LEFT");
    const std::uint16_t page_right_name = db.add_string("BTN_PAGE_RIGHT");
    const std::uint16_t card0_name = db.add_string("BTN_CARD_0");
    const std::uint16_t card1_name = db.add_string("BTN_CARD_1");

    auto patch_root_select = [&](const char* root_lay, const char* card_lay, float x0_l, float x0_r, float x1_l,
                                 float x1_r, float top_y, float bot_y) {
        std::size_t arr = 0;
        if (!find_layout_ents(root_lay, arr)) return;
        const std::uint32_t n = db.array_count(arr);
        if (n == 0) return;
        const std::vector<std::uint8_t> orig(db.body(arr), db.body(arr) + std::size_t(n) * std::size_t(esize));
        const std::uint16_t card_lay_str = db.add_string(card_lay);

        // Clone any existing SUBLAYOUT entity (such as BTN_ARROW_LEFT or first entity) as template.
        std::vector<std::uint8_t> tmpl(orig.begin(), orig.begin() + std::size_t(esize));
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint8_t* e = &orig[std::size_t(i) * std::size_t(esize)];
            const std::string en = db.string(detail::read_le<std::uint16_t>(e + o_name));
            if (en == "BTN_ARROW_LEFT" || en == "BTN_OK") {
                tmpl.assign(e, e + esize);
                break;
            }
        }
        const std::int32_t tmpl_vref = detail::read_le<std::int32_t>(tmpl.data() + o_verts);

        std::vector<std::uint8_t> c0 = tmpl;
        detail::write_le<std::uint16_t>(c0.data() + o_name, card0_name);
        detail::write_le<std::uint16_t>(c0.data() + o_lay, card_lay_str);
        if (o_vis >= 0) c0[std::size_t(o_vis)] = 1;
        detail::write_le<std::int32_t>(c0.data() + o_verts,
                                       make_rect_verts(tmpl_vref, x0_l, top_y, 0.5f, 0.5f, x0_r, bot_y, 0.5f, 0.5f));

        std::vector<std::uint8_t> c1 = tmpl;
        detail::write_le<std::uint16_t>(c1.data() + o_name, card1_name);
        detail::write_le<std::uint16_t>(c1.data() + o_lay, card_lay_str);
        if (o_vis >= 0) c1[std::size_t(o_vis)] = 1;
        detail::write_le<std::int32_t>(c1.data() + o_verts,
                                       make_rect_verts(tmpl_vref, x1_l, top_y, 0.5f, 0.5f, x1_r, bot_y, 0.5f, 0.5f));

        std::vector<std::uint8_t> out;
        out.reserve(std::size_t(esize) * std::size_t(n + 2u));
        bool inserted_cards = false;
        for (std::uint32_t i = 0; i < n; ++i) {
            std::vector<std::uint8_t> e(&orig[std::size_t(i) * std::size_t(esize)],
                                        &orig[std::size_t(i + 1u) * std::size_t(esize)]);
            const std::string en = db.string(detail::read_le<std::uint16_t>(e.data() + o_name));
            const bool is_win = en.ends_with("_WINDOW");
            if (is_win) {
                detail::write_le<std::uint16_t>(e.data() + o_name, header_main_name);
                detail::write_le<std::uint16_t>(e.data() + o_lay, header_main_lay);
                if (o_vis >= 0) e[std::size_t(o_vis)] = 1;
                const std::int32_t vref = detail::read_le<std::int32_t>(e.data() + o_verts);
                detail::write_le<std::int32_t>(
                    e.data() + o_verts,
                    make_rect_verts(vref, -208.0f, -127.0f, 0.5f, 0.5f, 205.0f, 108.0f, 0.5f, 0.5f));
            } else if (en == "BTN_ARROW_LEFT") {
                detail::write_le<std::uint16_t>(e.data() + o_name, page_left_name);
                const std::int32_t vref = detail::read_le<std::int32_t>(e.data() + o_verts);
                detail::write_le<std::int32_t>(
                    e.data() + o_verts,
                    make_rect_verts(vref, -arrow_outer, -38.0f, 0.5f, 0.5f, -arrow_inner, -13.0f, 0.5f, 0.5f));
            } else if (en == "BTN_ARROW_RIGHT") {
                detail::write_le<std::uint16_t>(e.data() + o_name, page_right_name);
                const std::int32_t vref = detail::read_le<std::int32_t>(e.data() + o_verts);
                detail::write_le<std::int32_t>(
                    e.data() + o_verts,
                    make_rect_verts(vref, arrow_inner, -38.0f, 0.5f, 0.5f, arrow_outer, -13.0f, 0.5f, 0.5f));
            }
            out.insert(out.end(), e.begin(), e.end());
            if (!inserted_cards && is_win) {
                out.insert(out.end(), c0.begin(), c0.end());
                out.insert(out.end(), c1.begin(), c1.end());
                inserted_cards = true;
            }
        }
        if (!inserted_cards) {
            out.insert(out.end(), c0.begin(), c0.end());
            out.insert(out.end(), c1.begin(), c1.end());
        }
        db.add_array(16, std::uint16_t(s_entity), n + 2u, out);
        db.replace_with_last(arr);
        ++patched;
    };
    patch_root_select("UI_SURVIVAL_SELECT_ENDLESS", "UI_SURVIVAL_MAIN", kSurvCard0LeftX, kSurvCard0RightX,
                      kSurvCard1LeftX, kSurvCard1RightX, kSurvCardTopY, kSurvCardTopY + kSurvCardH);
    patch_root_select("UI_SURVIVAL_SELECT_TIMED", "UI_SURVIVAL_MAIN", kSurvCard0LeftX, kSurvCard0RightX,
                      kSurvCard1LeftX, kSurvCard1RightX, kSurvCardTopY, kSurvCardTopY + kSurvCardH);
    patch_root_select("UI_CHAPTER_SELECT", "UI_CHAPTER_MAIN", kChapCard0LeftX, kChapCard0RightX, kChapCard1LeftX,
                      kChapCard1RightX, kChapCardTopY, kChapCardTopY + kChapCardH);

    // 2. Horizontally center the 480-unit Survival Results stats frame on widescreen displays.
    for (const char* res_lay : {"UI_SURVIVAL_RESULTS_ENDLESS", "UI_SURVIVAL_RESULTS_TIMED"}) {
        std::size_t arr = 0;
        if (!find_layout_ents(res_lay, arr)) continue;
        const std::uint32_t n = db.array_count(arr);
        std::vector<std::uint8_t> d(db.body(arr), db.body(arr) + std::size_t(n) * std::size_t(esize));
        bool changed = false;
        for (std::uint32_t i = 0; i < n; ++i) {
            std::uint8_t* e = &d[std::size_t(i) * std::size_t(esize)];
            const std::string en = db.string(detail::read_le<std::uint16_t>(e + o_name));
            if (en == "RESULTS_ENDLESS" || en == "RESULTS_TIMED") {
                const std::int32_t vref = detail::read_le<std::int32_t>(e + o_verts);
                detail::write_le<std::int32_t>(
                    e + o_verts,
                    make_rect_verts(vref, -240.0f, 0.0f, 0.5f, 0.0f, 240.0f, 0.0f, 0.5f, 1.0f));
                changed = true;
            }
        }
        if (changed) {
            db.add_array(16, std::uint16_t(s_entity), n, d);
            db.replace_with_last(arr);
            ++patched;
        }
    }

    // 3. Fix BTN_REGION bounds on UI_SURVIVAL_MAIN & UI_CHAPTER_MAIN so LayoutButton hit testing
    //    and menu_nav highlights cover the exact full card.
    auto fix_btn_region = [&](const char* card_lay, float w, float h) {
        std::size_t arr = 0;
        if (!find_layout_ents(card_lay, arr)) return;
        const std::uint32_t n = db.array_count(arr);
        std::vector<std::uint8_t> d(db.body(arr), db.body(arr) + std::size_t(n) * std::size_t(esize));
        bool changed = false;
        for (std::uint32_t i = 0; i < n; ++i) {
            std::uint8_t* e = &d[std::size_t(i) * std::size_t(esize)];
            if (db.string(detail::read_le<std::uint16_t>(e + o_name)) == "BTN_REGION") {
                const std::int32_t vref = detail::read_le<std::int32_t>(e + o_verts);
                detail::write_le<std::int32_t>(e + o_verts,
                                               make_rect_verts(vref, 1.0f, 1.0f, 0.0f, 0.0f, w, h, 0.0f, 0.0f));
                changed = true;
            }
        }
        if (changed) {
            db.add_array(16, std::uint16_t(s_entity), n, d);
            db.replace_with_last(arr);
            ++patched;
        }
    };
    fix_btn_region("UI_SURVIVAL_MAIN", kSurvCardW, kSurvCardH);
    fix_btn_region("UI_CHAPTER_MAIN", kChapCardW, kChapCardH);

    // 4. Hide placeholder ICON on UI_SURVIVAL_ON / UI_SURVIVAL_OFF and name+hide ICON_LOCK on
    //    UI_CHAPTER_ON / UI_CHAPTER_OFF (lock icon is drawn cleanly on top of the thumbnail when locked).
    if (o_vis >= 0) {
        for (const char* lay : {"UI_SURVIVAL_ON", "UI_SURVIVAL_OFF"}) {
            std::size_t arr = 0;
            if (!find_layout_ents(lay, arr)) continue;
            const std::uint32_t n = db.array_count(arr);
            std::vector<std::uint8_t> d(db.body(arr), db.body(arr) + std::size_t(n) * std::size_t(esize));
            bool changed = false;
            for (std::uint32_t i = 0; i < n; ++i) {
                std::uint8_t* e = &d[std::size_t(i) * std::size_t(esize)];
                if (db.string(detail::read_le<std::uint16_t>(e + o_name)) == "ICON") {
                    e[std::size_t(o_vis)] = 0;
                    changed = true;
                }
            }
            if (changed) {
                db.add_array(16, std::uint16_t(s_entity), n, d);
                db.replace_with_last(arr);
                ++patched;
            }
        }
        if (o_img >= 0) {
            const std::uint16_t lock_name = db.add_string("ICON_LOCK");
            for (const char* lay : {"UI_CHAPTER_ON", "UI_CHAPTER_OFF"}) {
                std::size_t arr = 0;
                if (!find_layout_ents(lay, arr)) continue;
                const std::uint32_t n = db.array_count(arr);
                std::vector<std::uint8_t> d(db.body(arr), db.body(arr) + std::size_t(n) * std::size_t(esize));
                bool changed = false;
                for (std::uint32_t i = 0; i < n; ++i) {
                    std::uint8_t* e = &d[std::size_t(i) * std::size_t(esize)];
                    if (db.string(detail::read_le<std::uint16_t>(e + o_img)) == "icons/icon_lock.tif") {
                        detail::write_le<std::uint16_t>(e + o_name, lock_name);
                        e[std::size_t(o_vis)] = 0;
                        changed = true;
                    }
                }
                if (changed) {
                    db.add_array(16, std::uint16_t(s_entity), n, d);
                    db.replace_with_last(arr);
                    ++patched;
                }
            }
        }
    }
    return patched > 0;
}

// Android's ui_frontend.m3g lacks the iPad-only card plates, page arrows, and lock icon that the
// Chapter Select layouts reference, so those entities draw nothing. Each entry swaps one missing image
// for matching Android artwork, or hides the entity when `to` is null. Coordinates are layout units with
// horizontal anchor `ax`; x0 > x1 mirrors the image.
struct SelectArtFallback {
    const char* layout;
    const char* from;
    const char* to;
    float x0, y0, x1, y1, ax;
};

inline constexpr const char* kAndroidLockIcon = "icons/icon_achievement_lock_on.tif";  // 14x16
inline constexpr float kAndroidLockIconW = 28.0f;
inline constexpr float kAndroidLockIconH = 32.0f;

inline constexpr std::array<SelectArtFallback, 12> kAndroidSelectArt = {{
    {"UI_CHAPTER_ON", "framework/play_select_bottom_mdl_on.tif", "framework_mainmenu/prfl_on_bg_btm.tif",
     0.0f, 83.0f, 154.0f, 143.0f, 0.0f},
    {"UI_CHAPTER_ON", "framework/play_select_bottom_side_on.tif", nullptr, 0, 0, 0, 0, 0},
    {"UI_CHAPTER_OFF", "framework/play_select_bottom_mdl_off.tif", "framework_mainmenu/prfl_off_bg_btm.tif",
     0.0f, 83.0f, 154.0f, 143.0f, 0.0f},
    {"UI_CHAPTER_OFF", "framework/play_select_bottom_side_off.tif", nullptr, 0, 0, 0, 0, 0},
    {"UI_BUTTON_ARROW_LEFT_OFF", "buttons/btn_arrow_menu_off.tif", "buttons/btn_btm_sml_off.tif",
     0.0f, 0.0f, 35.0f, 25.0f, 0.0f},
    {"UI_BUTTON_ARROW_LEFT_OFF", "icons/icon_arrow_menu.tif", "icons/icon_arrow_right.tif",
     23.0f, 5.0f, 12.0f, 20.0f, 0.0f},
    {"UI_BUTTON_ARROW_LEFT_ON", "buttons/btn_arrow_menu_on.tif", "buttons/btn_btm_sml_on.tif",
     -3.0f, -3.0f, 38.0f, 28.0f, 0.0f},
    {"UI_BUTTON_ARROW_LEFT_ON", "icons/icon_arrow_menu.tif", "icons/icon_arrow_right.tif",
     23.0f, 5.0f, 12.0f, 20.0f, 0.0f},
    {"UI_BUTTON_ARROW_RIGHT_OFF", "buttons/btn_arrow_menu_off.tif", "buttons/btn_btm_sml_off.tif",
     -35.0f, 0.0f, 0.0f, 25.0f, 1.0f},
    {"UI_BUTTON_ARROW_RIGHT_OFF", "icons/icon_arrow_menu.tif", "icons/icon_arrow_right.tif",
     -23.0f, 5.0f, -12.0f, 20.0f, 1.0f},
    {"UI_BUTTON_ARROW_RIGHT_ON", "buttons/btn_arrow_menu_on.tif", "buttons/btn_btm_sml_on.tif",
     -38.0f, -3.0f, 3.0f, 28.0f, 1.0f},
    {"UI_BUTTON_ARROW_RIGHT_ON", "icons/icon_arrow_menu.tif", "icons/icon_arrow_right.tif",
     -23.0f, 5.0f, -12.0f, 20.0f, 1.0f},
}};

namespace detail {

struct LayoutPoint {
    float x = 0.0f, y = 0.0f, ax = 0.0f, ay = 0.0f;  // offset in layout units + anchor (0..1) in the parent
};

// One entity handed to edit_layout_entities' callback. Changes are written back when it returns true.
struct LayoutEntityEdit {
    std::string name;
    std::string image;
    bool visible = true;
    std::vector<LayoutPoint> points;  // top-left and bottom-right for rectangles
};

// Calls fn(entity) for every entity of the layouts `wants(layout_id)` accepts. Changed entities get their own
// vertex array, so entities that shared one stay as they were.
template <class Wants, class Fn>
inline bool edit_layout_entities(sbin::Database& db, Wants&& wants, Fn&& fn) {
    const int s_layout = db.find_struct("Layout");
    const int s_entity = db.find_struct("Entity");
    const int s_vertex = db.find_struct("Vertex");
    if (s_layout < 0 || s_entity < 0 || s_vertex < 0) return false;
    const int o_id = db.field_offset(s_layout, "layoutId");
    const int o_ents = db.field_offset(s_layout, "entities");
    const int o_name = db.field_offset(s_entity, "entityName");
    const int o_img = db.field_offset(s_entity, "image");
    const int o_vis = db.field_offset(s_entity, "isVisible");
    const int o_verts = db.field_offset(s_entity, "vertices");
    const int o_x = db.field_offset(s_vertex, "x");
    const int o_y = db.field_offset(s_vertex, "y");
    const int o_ax = db.field_offset(s_vertex, "anchorx");
    const int o_ay = db.field_offset(s_vertex, "anchory");
    const int esize = db.struct_size(s_entity);
    if (o_id < 0 || o_ents < 0 || o_name < 0 || o_img < 0 || o_vis < 0 || o_verts < 0 || o_x < 0 || o_y < 0 ||
        o_ax < 0 || o_ay < 0 || esize <= 0)
        return false;

    bool any = false;
    const std::size_t original_count = db.object_count();
    for (std::size_t i = 0; i < original_count; ++i) {
        if (db.kind(i) != 0 || int(db.struct_of(i)) != s_layout) continue;
        const std::string layout = db.string(read_le<std::uint16_t>(db.body(i) + o_id));
        if (!wants(layout)) continue;
        const std::int32_t eref = read_le<std::int32_t>(db.body(i) + o_ents);
        if (eref < 0 || std::size_t(eref) >= original_count) continue;
        const std::size_t arr = std::size_t(eref);
        if (db.kind(arr) != 2 || db.array_elem_type(arr) != 16 || int(db.array_struct(arr)) != s_entity) continue;
        const std::uint32_t n = db.array_count(arr);
        std::vector<std::uint8_t> ents(db.body(arr), db.body(arr) + std::size_t(n) * std::size_t(esize));
        bool changed = false;
        for (std::uint32_t k = 0; k < n; ++k) {
            std::uint8_t* e = ents.data() + std::size_t(k) * std::size_t(esize);
            const std::int32_t vref = read_le<std::int32_t>(e + o_verts);
            if (vref < 0 || std::size_t(vref) >= db.object_count()) continue;
            const std::size_t varr = std::size_t(vref);
            const std::uint32_t vn = db.array_count(varr);
            const std::uint32_t stride = db.array_stride(varr);
            if (vn == 0u || stride == 0u) continue;
            std::vector<std::uint8_t> v(db.body(varr), db.body(varr) + std::size_t(vn) * std::size_t(stride));

            LayoutEntityEdit edit;
            edit.name = db.string(read_le<std::uint16_t>(e + o_name));
            edit.image = db.string(read_le<std::uint16_t>(e + o_img));
            edit.visible = e[std::size_t(o_vis)] != 0;
            for (std::uint32_t p = 0; p < vn; ++p) {
                const std::uint8_t* q = v.data() + std::size_t(p) * stride;
                edit.points.push_back(
                    {read_le<float>(q + o_x), read_le<float>(q + o_y), read_le<float>(q + o_ax), read_le<float>(q + o_ay)});
            }
            const std::string old_image = edit.image;
            if (!fn(layout, edit) || edit.points.size() != vn) continue;

            for (std::uint32_t p = 0; p < vn; ++p) {
                std::uint8_t* q = v.data() + std::size_t(p) * stride;
                write_le<float>(q + o_x, edit.points[p].x);
                write_le<float>(q + o_y, edit.points[p].y);
                write_le<float>(q + o_ax, edit.points[p].ax);
                write_le<float>(q + o_ay, edit.points[p].ay);
            }
            e[std::size_t(o_vis)] = edit.visible ? 1 : 0;
            if (edit.image != old_image) write_le<std::uint16_t>(e + o_img, db.add_string(edit.image));
            write_le<std::int32_t>(
                e + o_verts, std::int32_t(db.add_array(db.array_elem_type(varr), db.array_struct(varr), vn, v)));
            changed = true;
        }
        if (!changed) continue;
        db.add_array(16, std::uint16_t(s_entity), n, ents);
        db.replace_with_last(arr);
        any = true;
    }
    return any;
}

}  // namespace detail

// Applies kAndroidSelectArt. Call only when the iPad ui_frontend.m3g is not being served.
inline bool patch_android_select_art(sbin::Database& db) {
    return detail::edit_layout_entities(
        db,
        [](const std::string& layout) {
            return std::any_of(kAndroidSelectArt.begin(), kAndroidSelectArt.end(),
                               [&](const SelectArtFallback& f) { return layout == f.layout; });
        },
        [](const std::string& layout, detail::LayoutEntityEdit& e) {
            for (const auto& f : kAndroidSelectArt) {
                if (layout != f.layout || e.image != f.from) continue;
                if (!f.to) {
                    e.visible = false;
                    return true;
                }
                if (e.points.size() < 2) return false;
                e.image = f.to;
                e.points[0] = {f.x0, f.y0, f.ax, 0.0f};
                e.points[1] = {f.x1, f.y1, f.ax, 0.0f};
                return true;
            }
            return false;
        });
}

// Side arrows of the paged menus (Options, Survival Select, Chapter Select). The visible artwork is
// 35 x 25 units, inset 5 units horizontally and 24 vertically in its button.
inline constexpr float kArrowArtW = 35.0f;
inline constexpr float kArrowArtH = 25.0f;
inline constexpr float kArrowArtInsetX = 5.0f;
inline constexpr float kArrowArtInsetY = 24.0f;

// Retail iPad puts the Options arrows just outside the window frame, centred on its height. The frame of
// the 480 x 320 layouts the port uses spans x -208..197, y -144..108 around the screen centre.
inline constexpr float kOptionsFrameLeft = -208.0f;
inline constexpr float kOptionsFrameRight = 197.0f;
inline constexpr float kOptionsFrameCentreY = -18.0f;
inline constexpr float kOptionsRowsHalfW = 174.0f;  // the option rows reach this far from the centre
inline constexpr float kArrowScreenMargin = 4.0f;
inline constexpr float kArrowMinScale = 0.5f;

// Size of the arrows for a screen `layout_width` units wide: full size down to 4:3, smaller where only a
// narrow strip is left beside the option rows (5:4).
inline float menu_arrow_scale(float layout_width) {
    const float strip = layout_width * 0.5f - kArrowScreenMargin - kOptionsRowsHalfW;
    return std::clamp(strip / kArrowArtW, kArrowMinScale, 1.0f);
}

// Positions BTN_ARROW_LEFT/RIGHT on the title-screen and pause-menu Options, and sizes the shared arrow
// artwork and its hit area. Run after patch_android_select_art.
inline bool patch_menu_arrows(sbin::Database& db, float layout_width) {
    const float limit = layout_width * 0.5f - kArrowScreenMargin;
    const float left = std::max(kOptionsFrameLeft - kArrowArtW, -limit);
    const float right = std::min(kOptionsFrameRight + kArrowArtW, limit);
    const float top = kOptionsFrameCentreY - kArrowArtH * 0.5f - kArrowArtInsetY;
    const float scale = menu_arrow_scale(layout_width);

    const bool placed = detail::edit_layout_entities(
        db, [](const std::string& layout) { return layout == "UI_OPTIONS_MAIN" || layout == "HUD_OPTIONS"; },
        [&](const std::string&, detail::LayoutEntityEdit& e) {
            if (e.points.size() < 2 || (e.name != "BTN_ARROW_LEFT" && e.name != "BTN_ARROW_RIGHT")) return false;
            const float x0 = e.name == "BTN_ARROW_LEFT" ? left - kArrowArtInsetX : right + kArrowArtInsetX - kArrowArtW;
            e.points[0] = {x0, top, 0.5f, 0.5f};
            e.points[1] = {x0 + kArrowArtW, top + kArrowArtH, 0.5f, 0.5f};
            return true;
        });
    if (scale < 1.0f) {
        detail::edit_layout_entities(
            db, [](const std::string& layout) { return layout.starts_with("UI_BUTTON_ARROW_"); },
            [&](const std::string& layout, detail::LayoutEntityEdit& e) {
                if (layout == "UI_BUTTON_ARROW_LEFT" || layout == "UI_BUTTON_ARROW_RIGHT") {
                    if (e.name != "BTN_REGION") return false;
                    // keep the hit area off the option rows
                    const float inner = 2.0f * kArrowArtInsetX + kArrowArtW * scale;
                    for (auto& p : e.points)
                        if (p.x != 0.0f) p.x = std::copysign(inner, p.x);
                    return true;
                }
                for (auto& p : e.points) {
                    p.x *= scale;
                    p.y = kArrowArtH * 0.5f + (p.y - kArrowArtH * 0.5f) * scale;
                }
                return true;
            });
    }
    return placed;
}

struct KillBreakdown {
    int slashers = 0;
    int uber_slashers = 0;
    int lurkers = 0;
    int uber_lurkers = 0;
    int exploders = 0;
    int uber_exploders = 0;
    int pregnants = 0;
    int uber_pregnants = 0;
    int swarms = 0;
    int uber_swarms = 0;
    int brutes = 0;
    int uber_brutes = 0;
};

// Watches the end of a run, so that a player is never left without a results page. The limits are past what the game
// takes: up to 3.6 s from death to the end of the run (8.6 s with the one long death animation), and 2.5 s from
// there to a fully visible page.
class RunEndWatch {
public:
    static constexpr int kRunEndLateMs = 5000;       // dead, but the run has not ended
    static constexpr int kRunEndLateLongMs = 10000;  // the same with the long death animation
    static constexpr int kPageLateMs = 3500;         // the run has ended, but the page is not fully visible
    static constexpr int kMaxStepMs = 250;  // a longer frame (loading, a dragged window) counts as this much

    enum class Step { None, EndRun, ShowPage };

    // Once per frame. ShowPage repeats until the page is visible; after that the run needs nothing more.
    Step tick(int dt_ms, bool player_dead, bool run_ended, bool page_visible, bool long_death = false) {
        const int dt = std::clamp(dt_ms, 0, kMaxStepMs);
        if (!run_ended) {
            page_ms_ = 0;
            page_seen_ = false;
            dead_ms_ = player_dead ? dead_ms_ + dt : 0;
            if (dead_ms_ < (long_death ? kRunEndLateLongMs : kRunEndLateMs)) return Step::None;
            dead_ms_ = 0;  // (tried again after as long, should it have no effect)
            return Step::EndRun;
        }
        page_seen_ = page_seen_ || page_visible;
        if (page_seen_) return Step::None;
        page_ms_ += dt;
        return page_ms_ >= kPageLateMs ? Step::ShowPage : Step::None;
    }

    void reset() { *this = RunEndWatch{}; }
    int dead_ms() const { return dead_ms_; }  // how long the player was dead before the run ended
    int page_ms() const { return page_ms_; }  // how long the page has been awaited

private:
    int dead_ms_ = 0;
    int page_ms_ = 0;
    bool page_seen_ = false;
};

class Scheduler {
public:
    static constexpr int kDefaultMaxEnemies = 6;
    static constexpr int kDefaultMaxWithBrute = 3;
    static constexpr int kGlobalSpawnStaggerMs = 650;
    static constexpr int kMaxTickMs = 250;
    static constexpr int kComboWindowMs = 6000;
    static constexpr int kBannerDurationMs = 3500;
    static constexpr int kTimeBonusFlashMs = 1800;
    static constexpr int kCreditsFlashMs = 2400;
    static constexpr std::uint64_t kTimedDurationMs = 5u * 60u * 1000u;

    // Scoring and rewards, from the iPad game's Tweaks. The combo counts hits, not kills, and lasts until
    // kComboWindowMs pass without one. Each level pays once per combo: Credits in both modes, plus health in
    // Endless or time in 5 Minutes to Kill.
    struct ComboLevel {
        int hits;
        int credits;
        int health;
        int time_ms;
    };
    static constexpr std::array<ComboLevel, 5> kComboLevels{{
        {10, 50, 5, 1000},
        {20, 100, 15, 2000},
        {30, 500, 25, 5000},
        {40, 1000, 35, 10000},
        {50, 5000, 100, 20000},
    }};
    static constexpr int kScorePerBestComboHit = 1000;
    static constexpr int kScorePerLimb = 10;
    static constexpr int kEndlessMsPerPoint = 100;
    static constexpr int kScorePerCredit = 10;

    // Killing a Brute soon after it appears pays more.
    static constexpr int kBruteQuickKillMs = 60000;
    static constexpr int brute_credits(EnemyKind kind, int age_ms) {
        const bool quick = age_ms < kBruteQuickKillMs;
        if (kind == EnemyKind::Brute) return quick ? 2500 : 1000;
        if (kind == EnemyKind::UberBrute) return quick ? 5000 : 2000;
        return 0;
    }

    void reset(const ScenePlan& plan, Mode mode = Mode::Endless) {
        plan_ = plan;
        mode_ = mode;
        wave_states_.assign(plan_.waves.size(), WaveState{});
        for (std::size_t i = 0; i < plan_.waves.size(); ++i) {
            wave_states_[i].cur_delay_ms = std::max(250, plan_.waves[i].initial_spawn_delay_ms);
            wave_states_[i].cooldown_ms = 0;
            wave_states_[i].unlocked = false;
            wave_states_[i].spawned_once = false;
            wave_states_[i].next_zone_cursor = 0;
        }
        elapsed_ms_ = 0;
        remaining_ms_ = (mode_ == Mode::Timed) ? kTimedDurationMs : 0u;
        stagger_ms_ = 0;
        kills_ = 0;
        kill_breakdown_ = KillBreakdown{};
        kill_score_ = 0;
        limb_dismemberments_ = 0;
        best_combo_ = 0;
        combo_ = 0;
        combo_timer_ms_ = 0;
        last_combo_hit_id_ = kNoHitId;
        heals_ = true;
        bonus_credits_ = 0;
        last_credits_bonus_ = 0;
        credits_flash_ms_ = 0;
        current_wave_ = 0;
        wave_cursor_ = 0;
        dead_ = false;
        finished_ = false;
        banner_text_.clear();
        banner_ms_ = 0;
        last_time_bonus_ms_ = 0;
        time_bonus_flash_ms_ = 0;
        total_spawns_ = 0;
    }

    // Advances timers by dt_ms and appends indices of waves ready to trigger a spawn now.
    void tick(int dt_ms, int alive_enemies, bool brute_alive, int max_normal, int max_with_brute,
              std::vector<std::size_t>& due_waves_out) {
        due_waves_out.clear();
        if (dead_ || finished_ || dt_ms <= 0 || plan_.waves.empty()) return;
        const int dt = std::min(dt_ms, kMaxTickMs);
        elapsed_ms_ += std::uint64_t(dt);
        if (mode_ == Mode::Timed) {
            if (remaining_ms_ <= std::uint64_t(dt)) {
                remaining_ms_ = 0u;
                finished_ = true;
                banner_text_.clear();
                banner_ms_ = 0;
                time_bonus_flash_ms_ = 0;
                credits_flash_ms_ = 0;
                return;
            }
            remaining_ms_ -= std::uint64_t(dt);
        }

        if (combo_timer_ms_ > 0) {
            combo_timer_ms_ = std::max(0, combo_timer_ms_ - dt);
            if (combo_timer_ms_ == 0) combo_ = 0;
        }
        if (banner_ms_ > 0) {
            banner_ms_ = std::max(0, banner_ms_ - dt);
            if (banner_ms_ == 0) banner_text_.clear();
        }
        if (time_bonus_flash_ms_ > 0) {
            time_bonus_flash_ms_ = std::max(0, time_bonus_flash_ms_ - dt);
            if (time_bonus_flash_ms_ == 0) last_time_bonus_ms_ = 0;
        }
        if (credits_flash_ms_ > 0) {
            credits_flash_ms_ = std::max(0, credits_flash_ms_ - dt);
            if (credits_flash_ms_ == 0) last_credits_bonus_ = 0;
        }
        if (stagger_ms_ > 0) {
            stagger_ms_ = std::max(0, stagger_ms_ - dt);
        }

        // Unlock waves whose ActivateDelay has elapsed.
        for (std::size_t i = 0; i < plan_.waves.size(); ++i) {
            auto& ws = wave_states_[i];
            if (!ws.unlocked && elapsed_ms_ >= std::uint64_t(plan_.waves[i].activate_delay_ms)) {
                ws.unlocked = true;
                ws.cooldown_ms = 0;  // ready immediately once unlocked
                const int wave_num = int(i) + 1;
                if (wave_num > current_wave_) {
                    current_wave_ = wave_num;
                    set_wave_banner(wave_num, plan_.waves[i].spawner_label);
                }
            }
            if (ws.unlocked && ws.cooldown_ms > 0) {
                ws.cooldown_ms = std::max(0, ws.cooldown_ms - dt);
            }
        }

        const int cap = brute_alive ? (max_with_brute > 0 ? max_with_brute : kDefaultMaxWithBrute)
                                    : (max_normal > 0 ? max_normal : kDefaultMaxEnemies);
        if (alive_enemies >= cap || stagger_ms_ > 0) return;

        // Return ALL unlocked ready waves in priority order so a busy single-zone wave
        // (such as Wave 5 Brutes or Wave 10 Uber Brute) can never starve other waves:
        // 1. Newly unlocked waves that haven't spawned yet (newest first) make an immediate entrance.
        // 2. Remaining ready waves rotate fairly via wave_cursor_ so all active tiers stay mixed.
        const std::size_t n = plan_.waves.size();
        for (std::size_t rev = n; rev > 0; --rev) {
            const std::size_t i = rev - 1;
            const auto& w = plan_.waves[i];
            const auto& ws = wave_states_[i];
            if (!ws.unlocked || ws.spawned_once || ws.cooldown_ms > 0 || w.zone_indices.empty()) continue;
            due_waves_out.push_back(i);
        }
        for (std::size_t step = 0; step < n; ++step) {
            const std::size_t i = (wave_cursor_ + step) % n;
            const auto& w = plan_.waves[i];
            const auto& ws = wave_states_[i];
            if (!ws.unlocked || !ws.spawned_once || ws.cooldown_ms > 0 || w.zone_indices.empty()) continue;
            due_waves_out.push_back(i);
        }
    }

    // Call after successfully spawning from wave `wave_idx`.
    void on_wave_spawned(std::size_t wave_idx) {
        if (wave_idx >= wave_states_.size()) return;
        const auto& w = plan_.waves[wave_idx];
        auto& ws = wave_states_[wave_idx];
        ws.spawned_once = true;
        ws.cooldown_ms = ws.cur_delay_ms;
        ws.cur_delay_ms = std::max(w.min_spawn_time_ms, ws.cur_delay_ms - w.spawn_time_decay_ms);
        if (!w.zone_indices.empty()) {
            ws.next_zone_cursor = (ws.next_zone_cursor + 1u) % w.zone_indices.size();
        }
        if (!plan_.waves.empty()) {
            wave_cursor_ = (wave_idx + 1u) % plan_.waves.size();
        }
        stagger_ms_ = kGlobalSpawnStaggerMs;
        ++total_spawns_;
    }

    std::size_t zone_cursor(std::size_t wave_idx) const {
        return wave_idx < wave_states_.size() ? wave_states_[wave_idx].next_zone_cursor : 0u;
    }

    // Records a landed hit (iPad GameModeSurvival::RegisterHit) and returns the health it earns. Hits that share
    // an ID, such as one explosion striking several enemies, count once.
    int record_hit(int hit_id = kNoHitId) {
        if (dead_ || finished_) return 0;
        if (hit_id != kNoHitId) {
            if (hit_id == last_combo_hit_id_) return 0;
            last_combo_hit_id_ = hit_id;
        }
        ++combo_;
        best_combo_ = std::max(best_combo_, combo_);
        combo_timer_ms_ = kComboWindowMs;
        for (const ComboLevel& level : kComboLevels) {
            if (combo_ != level.hits) continue;
            award_credits(level.credits);
            if (mode_ != Mode::Timed) return heals_ ? level.health : 0;
            award_time(level.time_ms);
        }
        return 0;
    }

    // Records a Necromorph kill. In Timed mode, kills also extend the countdown clock per EA's iPad table.
    // `age_ms` is how long the enemy was alive; only Brute Credits depend on it.
    void record_kill(EnemyKind kind, int age_ms = 0) {
        if (dead_ || finished_) return;
        ++kills_;
        kill_score_ += kill_score(kind);
        switch (kind) {
        case EnemyKind::Slasher:
        case EnemyKind::SlasherAlt:
        case EnemyKind::Unknown:
        default:
            ++kill_breakdown_.slashers;
            break;
        case EnemyKind::UberSlasher:
            ++kill_breakdown_.uber_slashers;
            break;
        case EnemyKind::Lurker:
            ++kill_breakdown_.lurkers;
            break;
        case EnemyKind::UberLurker:
            ++kill_breakdown_.uber_lurkers;
            break;
        case EnemyKind::Exploder:
            ++kill_breakdown_.exploders;
            break;
        case EnemyKind::UberExploder:
            ++kill_breakdown_.uber_exploders;
            break;
        case EnemyKind::Pregnant:
            ++kill_breakdown_.pregnants;
            break;
        case EnemyKind::UberPregnant:
            ++kill_breakdown_.uber_pregnants;
            break;
        case EnemyKind::Swarm:
            ++kill_breakdown_.swarms;
            break;
        case EnemyKind::Brute:
        case EnemyKind::Boss:
            ++kill_breakdown_.brutes;
            break;
        case EnemyKind::UberBrute:
            ++kill_breakdown_.uber_brutes;
            break;
        }
        award_credits(brute_credits(kind, age_ms));
        if (mode_ == Mode::Timed) award_time(kill_time_bonus_ms(kind));
    }

    void record_limb_dismemberment() {
        if (!dead_ && !finished_) ++limb_dismemberments_;
    }

    void mark_dead() { dead_ = true; }

    const ScenePlan& plan() const { return plan_; }
    Mode mode() const { return mode_; }
    bool is_timed() const { return mode_ == Mode::Timed; }
    std::uint64_t elapsed_ms() const { return elapsed_ms_; }
    std::uint64_t remaining_ms() const { return remaining_ms_; }
    std::uint64_t display_clock_ms() const { return is_timed() ? remaining_ms_ : elapsed_ms_; }
    int last_time_bonus_ms() const { return time_bonus_flash_ms_ > 0 ? last_time_bonus_ms_ : 0; }
    int kills() const { return kills_; }
    const KillBreakdown& kill_breakdown() const { return kill_breakdown_; }
    // What the iPad results screen adds up, kept current during the run.
    int score() const {
        const int time_score = mode_ == Mode::Endless ? int(elapsed_ms_ / kEndlessMsPerPoint) : 0;
        return kill_score_ + best_combo_ * kScorePerBestComboHit + limb_dismemberments_ * kScorePerLimb + time_score;
    }
    int limb_dismemberments() const { return limb_dismemberments_; }
    int best_combo() const { return best_combo_; }
    int combo() const { return combo_; }
    int combo_ms_left() const { return combo_timer_ms_; }
    // Nothing restores health in a run from a Nightmare slot, as in its Story.
    void set_heals(bool heals) { heals_ = heals; }
    bool heals() const { return heals_; }
    // Combo and Brute Credits plus a tenth of the score.
    int credits_earned() const { return bonus_credits_ + score() / kScorePerCredit; }
    int last_credits_bonus() const { return credits_flash_ms_ > 0 ? last_credits_bonus_ : 0; }
    int current_wave() const { return current_wave_; }
    int total_waves() const { return int(plan_.waves.size()); }
    bool is_dead() const { return dead_; }
    bool is_finished() const { return finished_; }
    bool is_run_over() const { return dead_ || finished_; }
    int total_spawns() const { return total_spawns_; }
    const std::string& banner_text() const { return banner_text_; }

private:
    void award_credits(int amount) {
        if (amount <= 0) return;
        bonus_credits_ += amount;
        last_credits_bonus_ = amount;
        credits_flash_ms_ = kCreditsFlashMs;
    }
    void award_time(int bonus_ms) {
        if (bonus_ms <= 0) return;
        remaining_ms_ += std::uint64_t(bonus_ms);
        last_time_bonus_ms_ = bonus_ms;
        time_bonus_flash_ms_ = kTimeBonusFlashMs;
    }

    struct WaveState {
        bool unlocked = false;
        bool spawned_once = false;
        int cur_delay_ms = 5000;
        int cooldown_ms = 0;
        std::size_t next_zone_cursor = 0;
    };

    void set_wave_banner(int wave_num, const std::string& label) {
        if (wave_num >= int(plan_.waves.size()) && !plan_.waves.empty()) {
            banner_text_ = "MAX WAVE";
            banner_ms_ = kBannerDurationMs;
            return;
        }
        std::string pretty = label;
        for (char& c : pretty) c = char(std::toupper(static_cast<unsigned char>(c)));
        // Ignore generic map placeholders like "wave1".."wave10" (Boom Room / No Pressure).
        if (pretty.empty() || pretty.rfind("WAVE", 0) == 0) {
            banner_text_ = "WAVE " + std::to_string(wave_num);
        } else {
            banner_text_ = "WAVE " + std::to_string(wave_num) + " - " + pretty;
        }
        banner_ms_ = kBannerDurationMs;
    }

    ScenePlan plan_{};
    Mode mode_ = Mode::Endless;
    std::vector<WaveState> wave_states_;
    std::uint64_t elapsed_ms_ = 0;
    std::uint64_t remaining_ms_ = 0;
    int stagger_ms_ = 0;
    int kills_ = 0;
    KillBreakdown kill_breakdown_{};
    int kill_score_ = 0;
    int limb_dismemberments_ = 0;
    int best_combo_ = 0;
    int combo_ = 0;
    int combo_timer_ms_ = 0;
    int last_combo_hit_id_ = kNoHitId;
    bool heals_ = true;
    int bonus_credits_ = 0;
    int last_credits_bonus_ = 0;
    int credits_flash_ms_ = 0;
    int current_wave_ = 0;
    std::size_t wave_cursor_ = 0;
    bool dead_ = false;
    bool finished_ = false;
    int total_spawns_ = 0;
    std::string banner_text_;
    int banner_ms_ = 0;
    int last_time_bonus_ms_ = 0;
    int time_bonus_flash_ms_ = 0;
};

}  // namespace survival_core
