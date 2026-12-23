// Pure dynamic prompt formatting for PC/controller control hints, tutorials,
// loading tips, and context-aware swipe arrows (stomp vs. slash vs. grapple struggle).
// No SDL or guest memory dependencies so it can be unit-tested standalone.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "control_dispatch.h"

namespace input {

// Guest Hud stomp/slash arrow mode byte at [hud + 0x220]:
//   - slash (0): written by Hud::triggerSlashSuccess (0x69b98); renderHUDStompSlashSwipe
//                rotates the arrow by pi (pointing up, e.g. power switches).
//   - stomp (1): written by Hud::triggerStompSuccess (0x69bdc); renderHUDStompSlashSwipe
//                draws the arrow at 0 rad (pointing down, e.g. crates/corpses).
inline constexpr std::uint32_t kHudStompSlashModeOffset = 0x220u;

enum class HudStompSlashMode : std::uint8_t {
    slash = 0,
    stomp = 1,
};

// The game's HUD reuses the single string ID "SWIPE" for three distinct actions:
//   - slash:    Hud::renderHUDStompSlashSwipe with HudStompSlashMode::slash (upward arrow)
//   - stomp:    Hud::renderHUDStompSlashSwipe with HudStompSlashMode::stomp (downward arrow)
//   - struggle: Hud::renderHUDSwipe (Necromorph grab / swarm QTE)
enum class SwipePromptContext {
    struggle,
    stomp,
    slash,
};

inline constexpr SwipePromptContext swipe_context_for_hud_mode(std::uint8_t raw_mode) {
    return raw_mode == static_cast<std::uint8_t>(HudStompSlashMode::slash)
               ? SwipePromptContext::slash
               : SwipePromptContext::stomp;
}

struct PromptBindings {
    bool combine_kinesis = false;
    bool pad = false;
    std::string confirm_btn = "A";
    std::function<std::string(const char*)> key;
};

inline constexpr std::array<std::string_view, 40> kPromptIds = {
    "TAP_TO_CONTINUE",
    "SWIPE",
    "TAP",
    "SWIPE_HINT",
    "TUTORIAL_MOVE_TEXT",
    "TUTORIAL_LOOK_TEXT",
    "TUTORIAL_AIM_TEXT",
    "TUTORIAL_FIRE_TEXT",
    "TUTORIAL_MELEE_TEXT",
    "TUTORIAL_PLASMA_SAW_TEXT",
    "TUTORIAL_STOMP_TEXT",
    "TUTORIAL_QUICK_TURN_TEXT",
    "TUTORIAL_RELOAD_TEXT",
    "TUTORIAL_STASIS_TEXT",
    "TUTORIAL_KINESIS_TEXT",
    "TUTORIAL_LOCATOR_TEXT",
    "TUTORIAL_WEAPON_SELECT_TEXT",
    "TUTORIAL_ALT_FIRE_TEXT",
    "TUTORIAL_ALT_FIRE_PC_TEXT",
    "TUTORIAL_TILT_BUTTON",
    "TUTORIAL_ZERO_G_JUMP_TEXT",
    "TUTORIAL_BENCH_TEXT",
    "TUTORIAL_STORE_TEXT",
    "TUTORIAL_CORER_TEXT",
    "TUTORIAL_CORER_BEAM_TEXT",
    "TUTORIAL_REMOTE_SAW_TEXT",
    "TUTORIAL_SAW_SHOT_TEXT",
    "LOADING_TIP_02",
    "LOADING_TIP_06",
    "LOADING_TIP_07",
    "LOADING_TIP_08",
    "LOADING_TIP_09",
    "LOADING_TIP_12",
    "LOADING_TIP_13",
    "LOADING_TIP_14",
    "LOADING_TIP_15",
    "LOADING_TIP_16",
    "LOADING_TIP_17",
    "LOADING_TIP_18",
    "help_text",
};

inline bool is_prompt_id(std::string_view id) {
    for (std::string_view known : kPromptIds)
        if (known == id) return true;
    return false;
}

// The Help page (main menu > Info, and the pause menu): the original's sections, less the Heavy Pulse Rifle,
// which this port does not have. The pages of other languages keep the original text.
inline std::string help_page(const PromptBindings& b, const std::string& move_and_run) {
    const auto key = [&](const char* action) { return b.key(action); };
    const std::string look = b.pad ? "the Right Stick" : "the mouse";
    const std::string kinesis = b.combine_kinesis ? key("interact") : key("kinesis");
    const std::string saw = b.pad ? key("melee") + " with your weapon lowered" : key("melee");
    std::string text;
    const auto section = [&](const char* title, const std::string& body) {
        text += std::string(title) + "\r\n" + body + "\r\n\r\n";
    };
    text += "Controls\r\n\r\n";
    section("Move Character", move_and_run);
    section("Move Camera", "Use " + look + ".");
    section("180 Turn", "Press " + key("quick_turn") + ".");
    section("Aim", "Hold " + key("aim") + " to raise your weapon, then use " + look + ".");
    section("Fire Weapon", "Press " + key("fire") + " while aiming.");
    section("Secondary Fire Mode", "Press " + key("alt_fire") + " while aiming, outside Zero-G.");
    section("Reload", "Press " + key("reload") + ".");
    section("Plasma Saw", "Get close to an enemy or power box and press " + saw + ".");
    section("Stomp", "Get close to a crawling enemy or stomp box and press " + key("stomp") +
                         " with your weapon lowered.");
    section("Stasis", "Press " + key("stasis") + " to slow down enemies and machinery.");
    section("Kinesis", "If an item can be picked up with kinesis, a grip icon appears on that object. Press " + kinesis +
                           " to pick it up and again to drop it. Press " + key("fire") + " to launch it.");
    section("Interact", "Press " + key("interact") + " to use doors, lockers, Stores and Benches and to pick up items.");
    section("Zero-G Jump", "In a Zero-G area, look at a walkable surface and press " + key("jump") + ".");
    section("Locator", "Press " + key("locator") + " to show the way to your objective.");
    section("Change Weapons", b.pad ? "Press " + key("weapon_prev") + " or " + key("weapon_next") + "."
                                    : std::string("Press 1-4 or use the mouse wheel."));
    section("RIG", "Press " + key("rig") + " to open or close it.");
    section("Pause", "Press " + key("pause") + ".");
    text += "Controls can be changed in Options.\r\n\r\n\r\nWeapons\r\n\r\n";
    section("Plasma Cutter", "Primary Fire - shoots a vertical energy blast.\r\n"
                             "Secondary Fire - shoots a horizontal energy blast.");
    section("Ripper", "Primary Fire - shoots a remote controlled titanium blade. Steer it with " + look + ".\r\n"
                      "Secondary Fire - shoots a blade forward, slicing whatever is in its way.");
    section("Line Gun", "Primary Fire - shoots a horizontal energy beam.\r\n"
                        "Secondary Fire - shoots a timed mine that explodes, causing significant damage to enemies nearby.");
    section("Core Extractor", "Primary Fire - shoots four co-ordinated plasma beams.\r\n"
                              "Secondary Fire - shoots a powerful, concentrated plasma beam. Steer it with " + look + ".");
    text += "\r\nGrapple\r\n\r\nSometimes enemies will grapple your character. Tap " + key("melee") +
            " rapidly to fend them off, and to kill a Swarm that attaches to you.\r\n";
    return text;
}

inline bool format_prompt(std::string_view id, const PromptBindings& b, SwipePromptContext swipe_ctx,
                          std::string& out) {
    if (!b.key || !is_prompt_id(id)) return false;

    const bool pad = b.pad;
    auto key = [&](const char* action) { return b.key(action); };

    if (id == "TAP_TO_CONTINUE") {
        out = pad ? ("Press " + b.confirm_btn + " to continue") : "Press any key to continue";
        return true;
    }
    if (id == "SWIPE") {
        if (swipe_ctx == SwipePromptContext::stomp) {
            out = "Press " + key("stomp");
            return true;
        }
        // Both slash (upward arrow) and Necromorph grapple struggle use Melee (RT/R2 on controller, V on keyboard).
        out = "Press " + key("melee");
        return true;
    }
    if (id == "TAP") {
        out = "Tap " + key("melee");
        return true;
    }
    if (id == "SWIPE_HINT") {
        out = pad ? "D-pad Left / Right for more hints" : "Left / Right arrow keys for more hints";
        return true;
    }

    const std::string look = pad ? "Use the Right Stick" : "Move the mouse";
    if (id == "TUTORIAL_MOVE_TEXT" || id == "help_text") {
        const std::string fwd = key("move_forward"), back = key("move_back"), left = key("move_left"),
                          right = key("move_right");
        std::string move =
            fwd.size() == 1 && back.size() == 1 && left.size() == 1 && right.size() == 1
                ? (fwd + left + back + right)
                : (fwd + ", " + left + ", " + back + ", " + right);
        if (pad) move = "the Left Stick";
        const std::string run_toggle = key("run_toggle");
        const std::string move_run =
            (run_toggle != "-" && run_toggle != "?")
                ? ("Hold " + key("run") + " or press " + run_toggle + " to run.")
                : ("Hold " + key("run") + " to run.");
        out = "Use " + move + " to walk and strafe. " + move_run;
        if (id == "help_text") out = help_page(b, out);
        return true;
    }
    if (id == "TUTORIAL_LOOK_TEXT") {
        out = look + " to look around.";
        return true;
    }
    if (id == "TUTORIAL_AIM_TEXT") {
        out = "Hold " + key("aim") + " to raise your weapon. " + look + " to aim at the power box. Press " +
              key("fire") + " to fire.";
        return true;
    }
    if (id == "TUTORIAL_FIRE_TEXT") {
        out = "Press " + key("fire") + " with your weapon raised to fire. Target enemy's limbs to kill them quickly.";
        return true;
    }
    if (id == "TUTORIAL_MELEE_TEXT") {
        out = "Get close to the Power Box, press " + key("interact") + " to open it and press " + key("melee") +
              " to swing your Plasma Saw.";
        return true;
    }
    if (id == "TUTORIAL_PLASMA_SAW_TEXT") {
        out = "Press " + key("melee") + " to swing the Plasma Saw.";
        return true;
    }
    if (id == "TUTORIAL_STOMP_TEXT") {
        out = "Get close to the stomp box and press " + key("stomp") + " to smash it open.";
        return true;
    }
    if (id == "TUTORIAL_QUICK_TURN_TEXT") {
        out = "Press " + key("quick_turn") + " to quickly turn 180 degrees.";
        return true;
    }
    if (id == "TUTORIAL_RELOAD_TEXT") {
        out = "Press " + key("reload") + " to reload weapon.";
        return true;
    }
    if (id == "TUTORIAL_STASIS_TEXT") {
        out = "Press " + key("stasis") + " to fire a stasis blast at the door.";
        return true;
    }
    if (id == "TUTORIAL_KINESIS_TEXT" || id == "LOADING_TIP_07") {
        const std::string kin = b.combine_kinesis ? key("interact") : key("kinesis");
        out = "Press " + kin + " to grab an object with kinesis. Press " + kin + " again to drop it, or " +
              key("fire") + " to launch it.";
        return true;
    }
    if (id == "TUTORIAL_LOCATOR_TEXT" || id == "LOADING_TIP_08") {
        out = "Press " + key("locator") + " to access your locator.";
        return true;
    }
    if (id == "TUTORIAL_WEAPON_SELECT_TEXT" || id == "LOADING_TIP_17") {
        const std::string weapon_sel =
            !pad ? "Press 1-4 or use the mouse wheel"
                 : ("Use " + key("weapon_prev") + " / " + key("weapon_next"));
        if (id == "TUTORIAL_WEAPON_SELECT_TEXT")
            out = weapon_sel + " to select a weapon. " + key("rig") + " opens the RIG.";
        else
            out = weapon_sel + " to select a weapon.";
        return true;
    }
    if (id == "TUTORIAL_ALT_FIRE_TEXT" || id == "TUTORIAL_ALT_FIRE_PC_TEXT" || id == "TUTORIAL_TILT_BUTTON" ||
        id == "LOADING_TIP_02") {
        out = "Outside Zero-G, aim and press " + key("alt_fire") + " to switch fire modes.";
        return true;
    }
    if (id == "TUTORIAL_ZERO_G_JUMP_TEXT") {
        out = "Look at a walkable surface and press " + key("jump") + " to perform a Zero-G jump.";
        return true;
    }
    if (id == "TUTORIAL_BENCH_TEXT") {
        out = "Approach the Bench and press " + key("interact") +
              " to access the upgrade menu. Upgrading your RIG and weapons with Power Nodes is vital!";
        return true;
    }
    if (id == "TUTORIAL_STORE_TEXT") {
        out = "Approach the Store and press " + key("interact") +
              " to go shopping. You can buy new suits, ammo and extra Power Nodes.";
        return true;
    }
    if (id == "TUTORIAL_CORER_TEXT") {
        out = "Press " + key("fire") + " to fire four sheets of supercharged plasma.";
        return true;
    }
    if (id == "TUTORIAL_CORER_BEAM_TEXT") {
        out = look + " to direct the concentrated plasma beam.";
        return true;
    }
    if (id == "TUTORIAL_REMOTE_SAW_TEXT") {
        out = look + " to steer the remote saw";
        return true;
    }
    if (id == "TUTORIAL_SAW_SHOT_TEXT") {
        out = "Press " + key("fire") + " to fire a powerful high velocity saw blade.";
        return true;
    }
    if (id == "LOADING_TIP_06") {
        out = "Tap " + key("melee") + " rapidly if a Swarm attaches to you to kill them.";
        return true;
    }
    if (id == "LOADING_TIP_09") {
        out = "While steering the Ripper's Remote Saw you can press " + key("fire") +
              " at any time to launch the saw straight ahead.";
        return true;
    }
    if (id == "LOADING_TIP_12") {
        out = "Press " + key("quick_turn") + " to quickly turn 180 degrees.";
        return true;
    }
    if (id == "LOADING_TIP_13") {
        out = "Press " + key("reload") + " to reload your weapon.";
        return true;
    }
    if (id == "LOADING_TIP_14") {
        out = look + " to steer the Corer's secondary fire beam attack.";
        return true;
    }
    if (id == "LOADING_TIP_15") {
        out = "When using the Ripper's secondary fire, press " + key("fire") +
              " to fire a powerful high velocity saw blade.";
        return true;
    }
    if (id == "LOADING_TIP_16") {
        out = "Press " + key("stasis") +
              " to fire a stasis blast. Stasis slows down enemies dramatically for a short period of time.";
        return true;
    }
    if (id == "LOADING_TIP_18") {
        out = "In Zero-G, look at a walkable surface and press " + key("jump") + " to jump.";
        return true;
    }
    return false;
}

// Decodes UTF-8 into BMP UTF-16 code units (clamped to max_units, replacing non-BMP or malformed
// sequences with '?') for writing into the guest's 16-bit wchar_t eastl::basic_string buffer.
inline void utf8_to_utf16(std::string_view utf8, std::vector<uint16_t>& out, size_t max_units) {
    out.clear();
    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n && out.size() < max_units) {
        const uint8_t c = uint8_t(utf8[i]);
        if (c < 0x80) {
            out.push_back(uint16_t(c));
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < n && (uint8_t(utf8[i + 1]) & 0xC0) == 0x80) {
            const uint32_t cp = ((uint32_t(c & 0x1F) << 6) | uint32_t(uint8_t(utf8[i + 1]) & 0x3F));
            out.push_back(cp >= 0x80 ? uint16_t(cp) : uint16_t('?'));
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n && (uint8_t(utf8[i + 1]) & 0xC0) == 0x80 &&
                   (uint8_t(utf8[i + 2]) & 0xC0) == 0x80) {
            const uint32_t cp = ((uint32_t(c & 0x0F) << 12) | (uint32_t(uint8_t(utf8[i + 1]) & 0x3F) << 6) |
                                 uint32_t(uint8_t(utf8[i + 2]) & 0x3F));
            const bool valid = cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF);
            out.push_back(valid ? uint16_t(cp) : uint16_t('?'));
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n && (uint8_t(utf8[i + 1]) & 0xC0) == 0x80 &&
                   (uint8_t(utf8[i + 2]) & 0xC0) == 0x80 && (uint8_t(utf8[i + 3]) & 0xC0) == 0x80) {
            out.push_back(uint16_t('?'));
            i += 4;
        } else {
            out.push_back(uint16_t('?'));
            i += 1;
        }
    }
}

}  // namespace input
