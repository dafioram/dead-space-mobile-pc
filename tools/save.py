#!/usr/bin/env python3
"""Summary of a Dead Space save folder: missing achievements with their progress, and what each save slot holds,
including its objectives and what waits for it from Survival.
Read-only: it never writes to a save. The file format is handled by sbin.py; its `set` command edits single values.

usage:
  save.py [FOLDER] [--all]
  save.py [FOLDER] --check

FOLDER is a userdata folder (the default is the one next to a local build), or the folder with the .sb files itself.
--all lists every achievement, not only the missing ones.
--check looks for values that do not make sense, for example after editing a save or using debug options:
  impossible  the game itself cannot produce this; the exit code is then 1
  unusual     possible, but only with debug options, level jumps, an edited file or an unlikely game
A clean result does not prove that a save is untouched: a changed value within the normal range looks normal.
"""
import argparse
import os
import sys

import sbin

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SAVE_DIR = os.path.join("data", "data", "com.ea.deadspace", "files", "var")
DEFAULT_FOLDERS = ("build-windows/userdata", "build/userdata", "userdata")
SPEED_RUN_MS = 2 * 60 * 60 * 1000


def counter(key):
    return lambda a: a.get(key, 0)


def slot_of(key, index):
    """One entry of a counter array. The indices are the game's WeaponType / EnemyType (docs/SAVE_FORMAT.md)."""
    return lambda a: (a.get(key) or [0] * (index + 1))[index]


STASIS, SAW, CUTTER, RIPPER, LINE_GUN, CORER = 1, 2, 3, 4, 5, 6  # WeaponType
SLASHER = 3  # EnemyType

# id: (title, what it needs, counter, target). The targets are the game's own (achievements.sb), which do not always
# match the id. Achievements without a counter are judged by the game at one moment, so there is no progress to show.
ACHIEVEMENTS = {
    "CHAPTER_01": ("Call me Vandal", "finish Chapter 3 and the Mines Tram"),
    "CHAPTER_02": ("Consequences", "finish Chapter 5 and the Water Tram"),
    "CHAPTER_03": ("Down the tubes", "finish Chapter 7 and the Food Tram"),
    "CHAPTER_04": ("Food for thought", "finish Chapter 9 and the Tube Tram"),
    "CHAPTER_05": ("Fool me twice", "finish Chapter 10 and the Titan Tram"),
    "COMPLETE_GAME": ("Redemption", "complete the game"),
    "COMPLETE_GAME_HARD": ("Epic Tier 3 Engineer", "complete the game on Hard or Nightmare"),
    "SPEED_RUN": ("Speed Run", "complete the game within 2 hours of play time"),
    "KILL_BOSS_PLASMA_CUTTER": ("One Gun", "complete the game without firing the Ripper, Line Gun or Corer"),
    "FIND_EVERY_WEAPON": ("Finders Keepers", "find every weapon"),
    "FULL_SUIT_UPGRADE": ("Dressed to kill", "buy the Level 4 Suit"),
    "UPGRADE_EVERY_WEAPON": ("Maxed Out", "buy every Bench upgrade"),
    "CREDITS_SPENT_100K": ("Big Spender", "spend 100,000 Credits at the Store", counter("creditsSpent"), 100000),
    "FIND_PENG": ("There's Always Peng!", "find the Peng treasure in Chapter 12"),
    "DISMEMBER_20": ("Amputator", "dismember 20 limbs", counter("limbDismemberments"), 20),
    "DISMEMBER_500": ("Surgeon", "dismember 250 limbs", counter("limbDismemberments"), 250),
    "DISMEMBER_1000": ("Butcher", "dismember 500 limbs", counter("limbDismemberments"), 500),
    "DISMEMBER_2_WITH_1": ("Double Tap", "dismember 2 limbs with one shot"),
    "DISMEMBER_3_WITH_1": ("Triple Play", "dismember 3 limbs with one shot"),
    "DISMEMBER_4_WITH_1": ("Didn't have a chance", "dismember 4 limbs with one shot"),
    "DECAPITATE_SLASHER": ("Off with his head!", "decapitate a Slasher", slot_of("enemyDecapitations", SLASHER), 1),
    "GRAB_BREAK_50": ("Up Close and Personal", "sever 50 limbs while grabbed", counter("grabBreaks"), 50),
    "KILL_WITH_PLASMA_CUTTER_30": ("Tool Time", "30 kills with the Plasma Cutter", slot_of("weaponKills", CUTTER), 30),
    "KILL_WITH_RIPPER_30": ("A Cut Above", "30 kills with the Ripper", slot_of("weaponKills", RIPPER), 30),
    "KILL_WITH_LINE_GUN_30": ("Eviscerator", "30 kills with the Line Gun", slot_of("weaponKills", LINE_GUN), 30),
    "KILL_WITH_CORER_30": ("Hardcorer", "30 kills with the Corer", slot_of("weaponKills", CORER), 30),
    "MELEE_KILL_30": ("Groovy", "30 kills with the Plasma Saw", counter("meleeKills"), 30),
    "STOMP_KILL_SLASHER_20": ("Stomping good time", "50 stomp kills", lambda a: sum(a.get("enemyStomps") or []), 50),
    "KINESIS_HIT": ("Armstrong", "hit 50 targets with Kinesis", counter("kinesisHits"), 50),
    "STASIS_HIT_10": ("Stay Frosty", "use Stasis on 10 enemies", slot_of("weaponHits", STASIS), 10),
    "STASIS_HIT_30": ("Take your time", "use Stasis on 30 enemies", slot_of("weaponHits", STASIS), 30),
    "STASIS_HIT_50": ("Freeze", "use Stasis on 50 enemies", slot_of("weaponHits", STASIS), 50),
    "STASIS_DISMEMBER": ("Stop, Hammer Time", "kill a Necromorph in Stasis with the Plasma Saw"),
    "KILL_2_WITH_1": ("Double Kill!", "kill 2 Necromorphs with one shot"),
    "PLASMA_SAW_BRUTE": ("Brutal", "kill a Brute with only the Plasma Saw (Stasis is allowed)"),
    "EXPLODER_KILL": ("Be Efficient", "kill a Necromorph with an Exploder's severed pustule"),
    "EXPLOSIVE_CAN_KILL": ("Kaboom", "kill a Necromorph with an explosive canister"),
    "KILL_SWARM_NO_JUMP": ("Not so fast", "kill a whole Swarm before any of it jumps on you"),
    "BURST_SAC": ("It's a boy!", "burst a Pregnant's stomach"),
    "PREGNANT_KILL_NO_SAC": ("Don't harm the baby", "kill a Pregnant without bursting its stomach"),
}

LEVELS = {
    "01_gov_01": "Chapter 1", "01_gov_02": "Chapter 2", "01_gov_03": "Chapter 3", "01_gov_04": "Mines Tram",
    "02_mines_01": "Chapter 4", "02_mines_02": "Chapter 5", "02_mines_03": "Water Tram",
    "03_water_01": "Chapter 6", "03_water_02": "Chapter 7", "03_water_03": "Food Tram",
    "04_food_01": "Chapter 8", "04_food_02": "Chapter 9", "04_food_03": "Tube Tram",
    "05_tube_01": "Chapter 10", "05_tube_03": "Titan Tram",
    "06_titan_01": "Chapter 11", "06_titan_reactor_01": "Chapter 12",
}
# Bench upgrades per list of `bench_purchases`: name, and the links of its tree as "upgrade<upgrade before it"
# (the entity names in the game's layouts). Upgrades that never stand on the left are where a tree starts.
BENCH = (
    ("Plasma Cutter", "BLANK1<CAP2 BLANK2<DMG2 CAP2<DMG1 CAP3<BLANK2 CAP3<DMG3 CAP4<REL2 CAP5<CAP4 DMG2<CAP1 DMG3<BLANK1 "
                      "DMG4<CAP4 REL1<CAP2 REL1<DMG2 REL2<DMG3 SPD1<BLANK1 SPD1<REL1 SPD2<REL2"),
    ("Ripper", "BLANK1<DUR1 BLANK1<REL1 BLANK2<REL1 BLANK3<DUR1 BLANK4<DMG2 BLANK4<DUR2 BLANK5<DMG2 CAP2<BLANK1 "
               "CAP2<BLANK2 CAP2<BLANK3 CAP3<BLANK5 CAP3<REL2 CAP4<BLANK5 CAP4<DMG3 DMG2<BLANK3 DMG3<CAP3 DUR1<CAP1 "
               "DUR2<BLANK2 REL1<DMG1 REL2<DUR2"),
    ("Line Gun", "BLANK1<CAP2 BLANK2<DMG3 BLANK2<WID1 CAP2<DMG1 CAP3<BLANK1 CAP3<DMG2 CAP4<WID1 DMG2<REL1 DMG3<DMG2 "
                 "DMG4<WID2 MIN1<CAP2 MIN1<CAP3 MIN1<REL1 MIN2<DMG3 REL1<CAP1 WID1<BLANK1 WID2<CAP4 WID2<MIN2"),
    ("Corer", "BLANK1<DMG1 BLANK2<DMG1 BLANK3<CAP2 BLANK4<DUR1 BLANK5<CAP3 CAP2<SPD1 CAP3<BLANK2 CAP4<SPD2 DMG1<CAP1 "
              "DMG2<BLANK4 DMG2<BLANK5 DMG2<CAP4 DMG3<BLANK5 DUR1<BLANK1 DUR1<BLANK2 DUR1<BLANK3 DUR2<DMG2 SPD2<BLANK3"),
    ("Stasis", "BLANK2<BLANK1 BLANK3<BLANK2 BLANK3<ENG1 BLANK3<ENG2 BLANK4<ENG3 DUR1<BLANK2 DUR2<ENG2 DUR3<BLANK4 "
               "ENG1<DUR1 ENG3<DUR2"),
    ("RIG", "AIR1<BLANK3 AIR2<BLANK5 BLANK1<HP1 BLANK2<BLANK1 BLANK3<BLANK2 BLANK4<BLANK3 BLANK5<BLANK4 BLANK6<BLANK5 "
            "HP2<BLANK2 HP3<BLANK4 HP4<BLANK6"),
)
RIG = 5  # index in BENCH
# save key: (name, clip size, its increase per CAP upgrade, ammo type, ammo per stack). Index = the one in BENCH.
GUNS = {
    "plasmacutter": ("Plasma Cutter", 10, 2, "AMMO_PLASMA_CUTTER", 15),
    "ripper": ("Ripper", 8, 2, "AMMO_RIPPER", 7),
    "linegun": ("Line Gun", 5, 1, "AMMO_LINE_GUN", 6),
    "corer": ("Corer", 1, 1, "AMMO_CORER", 4),
}
RIFLE = "burst_rifle"  # the Heavy Pulse Rifle: only in iPad saves, and it uses no ammo (docs/SAVE_FORMAT.md)
HEALTH, HEALTH_PER_UPGRADE = 200, 25
MAX_LEVELS = {"upgrade_level_rig": 3, "upgrade_level_health": 4, "upgrade_level_o2": 2}
SHORTEST_LEVEL_MS = 60 * 1000  # a level finished faster than this was skipped, not played
# save key: (name, the level it is found in, whether the game cannot be played on without it)
FOUND_IN = {
    "plasmasaw_available": ("Plasma Saw", "01_gov_01", True),
    "plasmacutter": ("Plasma Cutter", "01_gov_01", True),
    "telekinesis_available": ("Kinesis Module", "01_gov_01", True),
    "stasis": ("Stasis Module", "01_gov_02", True),
    "ripper": ("Ripper", "01_gov_03", False),
    "linegun": ("Line Gun", "03_water_01", False),
    "corer": ("Corer", "04_food_02", False),
}
IMPOSSIBLE, UNUSUAL = "impossible", "unusual"

DIFFICULTIES = {"SOFT": "Easy", "NORMAL": "Medium", "HARD": "Hard", "DIFF_NIGHT": "Nightmare"}


def plain(node):
    """A decoded sbin.py node as ordinary dicts, lists and values."""
    if node.kind == "dict":
        return {key: plain(child) for key, child in node.items}
    if node.kind == "array":
        return [plain(child) for _, child in node.items]
    return node.value


def read(path):
    """The decoded file, or None if there is none."""
    return plain(sbin.build_tree(sbin.load(path))) if os.path.isfile(path) else None


def find_saves(folder):
    """The folder with the .sb files, given that folder or a userdata folder."""
    for path in (folder, os.path.join(folder, SAVE_DIR)):
        if any(os.path.isfile(os.path.join(path, name)) for name in ("settings.sb", "AchievementsSave.sb")):
            return path
    raise sbin.Problem("no save files in %s" % folder)


def default_folder():
    for name in DEFAULT_FOLDERS:
        if os.path.isdir(os.path.join(ROOT, name, SAVE_DIR)):
            return os.path.join(ROOT, name)
    raise sbin.Problem("no userdata folder found next to a local build: give the folder")


def achievement_lines(data, show_all=False):
    done = {a["name"]: bool(a["complete"]) for a in data.get("achievementCompletes") or []}
    lines = ["Achievements: %d of %d" % (sum(done.values()), len(done))]
    order = list(ACHIEVEMENTS)
    for name in sorted(done, key=lambda n: order.index(n) if n in ACHIEVEMENTS else len(order)):
        complete = done[name]
        if complete and not show_all:
            continue
        title, needs, *count = ACHIEVEMENTS.get(name, (name, "?"))
        progress = ""
        if count and not complete:
            progress = "  (%d of %d)" % (min(count[0](data), count[1]), count[1])
        lines.append("  %s %-22s %s%s" % ("[x]" if complete else "[ ]", title, needs, progress))
    return lines, done


def play_time(ms):
    minutes = ms // 60000
    return "%dh %02dm" % (minutes // 60, minutes % 60)


def weapon_lines(player):
    """What the player carries: each gun's loaded + spare rounds, and the rest of the gear."""
    weapons = player.get("weapons") or {}
    if not weapons:  # a level save made before the player first appeared
        return []
    spare = {}
    for item in (player.get("inventory") or {}).get("items") or []:
        spare[item["type"]] = spare.get(item["type"], 0) + item["count"]
    have = lambda key: weapons.get(key, {}).get("available")
    in_hand = lambda key: " (in hand)" if weapons[key].get("current") else ""
    guns = ["%s %d + %d%s" % (gun[0], weapons[key].get("clip", 0), spare.get(gun[3], 0), in_hand(key))
            for key, gun in GUNS.items() if have(key)]
    if have(RIFLE):
        guns.append("Heavy Pulse Rifle" + in_hand(RIFLE))
    gear = [name for name, got in (("Plasma Saw", player.get("plasmasaw_available")), ("Stasis", have("stasis")),
                                   ("Kinesis", player.get("telekinesis_available"))) if got]
    return ["     guns, loaded + spare: " + (", ".join(guns) or "none"), "     other gear: " + (", ".join(gear) or "none")]


def objective_lines(save):
    """How far the level is. The checkpoint lists its objectives by their internal names; a level save has none."""
    states = {name: o.get("state") for name, o in (save.get("objectives") or {}).items()}
    if not states:
        return []
    named = lambda state: [name for name, value in states.items() if sbin.OBJECTIVE_STATES.get(value) == state]
    return ["     objectives: %d of %d done, active: %s" % (len(named("done")), len(states), ", ".join(named("active")) or "none")]


def survival_lines(folder, slot):
    """The Credits and Power Nodes from Survival that the slot's Story has not been given yet."""
    data = read(os.path.join(folder, "%02d_SurvivalSave.sb" % slot)) or {}
    waiting = [text % data[key] for key, text in (("credits", "%d Credits"), ("nodes", "%d Power Nodes")) if data.get(key)]
    return ["     waiting from Survival: " + ", ".join(waiting)] if waiting else []


def slot_lines(folder, slot, active, done):
    if not active:
        return ["  %d  empty" % (slot + 1)] + survival_lines(folder, slot)
    saves = [read(os.path.join(folder, "%02d_%s.sb" % (slot, kind))) for kind in ("CheckpointSave", "LevelSave")]
    saves = [s for s in saves if s]
    if not saves:
        return ["  %d  in use, but its save files are missing" % (slot + 1)]
    save = max(saves, key=lambda s: s.get("misc", {}).get("time", 0))  # the checkpoint if they are equal
    misc, level = save.get("misc", {}), save.get("current_level", {}).get("level_id")
    time = misc.get("time", 0)
    notes = []
    if misc.get("plus"):
        notes.append("New Game+")
    if misc.get("gameCompleted") and level:
        notes.append("finished before")
    # Neither is reset by New Game+, only by deleting the slot.
    if not done.get("SPEED_RUN") and time > SPEED_RUN_MS:
        notes.append("too late for Speed Run")
    if not done.get("KILL_BOSS_PLASMA_CUTTER") and misc.get("nonPlasmaCutterUsed"):
        notes.append("One Gun ruled out")
    difficulty = misc.get("difficulty")
    where = LEVELS.get(level, "?") if level else "Finished"
    line = "  %d  %-11s %-20s %-10s %8s  %s" % (slot + 1, where, level or "", DIFFICULTIES.get(difficulty, difficulty),
                                                play_time(time), ", ".join(notes))
    return [line.rstrip()] + weapon_lines(save.get("player") or {}) + objective_lines(save) + survival_lines(folder, slot)


def owned(player):
    """The names of what the player carries, as in FOUND_IN."""
    weapons = player.get("weapons") or {}
    names = [key for key in (*GUNS, "stasis") if weapons.get(key, {}).get("available")]
    return names + [key for key in ("plasmasaw_available", "telekinesis_available") if player.get(key)]


def check_bench(purchases, player):
    for index, bought in enumerate(purchases):
        if index >= len(BENCH):
            break
        name, tree = BENCH[index]
        links = [link.split("<") for link in tree.split()]
        known = {node for link in links for node in link}
        bought = [node[4:] if str(node).startswith("BTN_") else str(node) for node in bought]
        for node in sorted(set(bought) - known):
            yield IMPOSSIBLE, "%s: there is no Bench upgrade %s" % (name, node)
        for node in sorted({node for node in bought if bought.count(node) > 1}):
            yield IMPOSSIBLE, "%s: Bench upgrade %s was bought twice" % (name, node)
        reached = (known - {after for after, _ in links}) & set(bought)
        while True:  # follow the links both ways, whatever order the upgrades were bought in
            more = {b for a, b in links if a in reached} | {a for a, b in links if b in reached}
            more = (more & set(bought)) - reached
            if not more:
                break
            reached |= more
        for node in sorted((set(bought) & known) - reached):
            yield IMPOSSIBLE, "%s: Bench upgrade %s was bought without the ones leading to it" % (name, node)
        if index == RIG and player:
            for prefix, key, label in (("HP", "upgrade_level_health", "health"), ("AIR", "upgrade_level_o2", "oxygen")):
                count = sum(node.startswith(prefix) for node in set(bought))
                if count != player.get(key, 0):
                    yield IMPOSSIBLE, "RIG: %d %s upgrades bought at the Bench, but the level is %d" % (
                        count, label, player.get(key, 0))


def check_player(player, purchases):
    for key, most in MAX_LEVELS.items():
        if not 0 <= player.get(key, 0) <= most:
            yield IMPOSSIBLE, "%s is %d (0 to %d)" % (key, player[key], most)
    most = HEALTH + HEALTH_PER_UPGRADE * player.get("upgrade_level_health", 0)
    if not 0 < player.get("hp", most) <= most + 0.5:
        yield IMPOSSIBLE, "health is %g (at most %d with these upgrades)" % (player["hp"], most)
    weapons, inventory = player.get("weapons") or {}, player.get("inventory") or {}
    in_hand = [key for key, weapon in weapons.items() if weapon.get("current")]
    if len(in_hand) > 1:
        yield IMPOSSIBLE, "%d weapons are in hand at once" % len(in_hand)
    for key in in_hand:
        if not weapons[key].get("available"):
            yield IMPOSSIBLE, "the weapon in hand (%s) is not owned" % key
    stacks = {}
    for item in inventory.get("items") or []:
        stacks.setdefault(item["type"], []).append(item["count"])
    for index, (key, (name, clip, per_upgrade, ammo, per_stack)) in enumerate(GUNS.items()):
        weapon = weapons.get(key, {})
        upgrades = sum(str(node).startswith("BTN_CAP") for node in purchases[index]) if index < len(purchases) else 0
        most = clip + per_upgrade * upgrades
        if weapon.get("clip", 0) > most:
            yield IMPOSSIBLE, "%s: %d rounds loaded, but it holds %d" % (name, weapon["clip"], most)
        if index < len(purchases) and purchases[index] and not weapon.get("available"):
            yield UNUSUAL, "%s: has Bench upgrades, but the gun is not owned" % name
        counts = stacks.pop(ammo, [])
        if any(not 0 < count <= per_stack for count in counts):
            yield IMPOSSIBLE, "%s: an ammo stack of %d (1 to %d fit)" % (name, max(counts, key=abs), per_stack)
        if len(counts) > 1 + upgrades:
            yield UNUSUAL, "%s: %d ammo stacks, but there is room for %d" % (name, len(counts), 1 + upgrades)
    for kind in stacks:
        if kind != "PENG":
            yield IMPOSSIBLE, "unknown item %s" % kind
    for key in ("credits", "nodes"):
        if inventory.get(key, 0) < 0:
            yield IMPOSSIBLE, "%s is negative (%d)" % (key, inventory[key])


def check_progress(level, misc, player):
    """How far the game has got, against what the player has. A finished game carries everything into New Game+."""
    order = list(LEVELS)
    reached = order.index(level)
    if not (misc.get("plus") or misc.get("gameCompleted")):
        have = owned(player)
        for key, (name, found, needed) in FOUND_IN.items():
            if key in have and reached < order.index(found):
                yield UNUSUAL, "has the %s, which is found in %s" % (name, LEVELS[found])
            if player and needed and key not in have and reached > order.index(found):
                yield UNUSUAL, "is past %s without the %s" % (LEVELS[found], name)
        if misc.get("time", 0) < reached * SHORTEST_LEVEL_MS:
            yield UNUSUAL, "reached %s with only %s of play time" % (LEVELS[level], play_time(misc.get("time", 0)))


def check_states(save):
    for name, objective in (save.get("objectives") or {}).items():
        if objective.get("state", 1) not in sbin.OBJECTIVE_STATES:
            yield IMPOSSIBLE, "objective %s has the unknown state %s" % (name, objective["state"])
    for name, actor in (save.get("actors") or {}).items():
        if "state" in actor and actor["state"] not in sbin.PICKUP_STATES:  # only pickups have one
            yield IMPOSSIBLE, "pickup %s has the unknown state %s" % (name, actor["state"])
    unknown = (save.get("player") or {}).get("tutorial_flags", 0) & ~sum(sbin.TUTORIAL_FLAGS)
    if unknown:
        yield IMPOSSIBLE, "tutorial_flags has bits the game never sets (0x%x)" % (unknown & 0xFFFFFFFF)


def check_survival(data):
    for name, values in [("", data)] + [(key + ".", value) for key, value in data.items() if isinstance(value, dict)]:
        for key, value in values.items():
            if isinstance(value, int) and value < 0:
                yield IMPOSSIBLE, "%s%s is negative (%d)" % (name, key, value)


def check_save(save, kind):
    current, misc = save.get("current_level") or {}, save.get("misc") or {}
    player, purchases = save.get("player") or {}, save.get("bench_purchases") or []
    level = current.get("level_id")
    if current.get("savetype") != kind:
        yield IMPOSSIBLE, "savetype is %r, but this file holds a %s" % (current.get("savetype"), kind)
    if misc.get("difficulty") not in DIFFICULTIES:
        yield IMPOSSIBLE, "unknown difficulty %r" % misc.get("difficulty")
    if misc.get("time", 0) < 0:
        yield IMPOSSIBLE, "the play time is negative"
    if misc.get("plus") and not misc.get("gameCompleted"):
        yield IMPOSSIBLE, "is a New Game+, but the game was never finished"
    if current.get("cheat_game"):
        yield UNUSUAL, "the game marked it as started with a debug option (cheat_game)"
    yield from check_states(save)
    yield from check_bench(purchases, player)
    if player:  # a level save made before the player first appeared has none
        yield from check_player(player, purchases)
    if level in LEVELS:
        yield from check_progress(level, misc, player)
    elif level or not misc.get("gameCompleted"):  # empty in a finished game until New Game+ is started
        yield IMPOSSIBLE, "unknown level %r" % level


def check_pair(start, checkpoint):
    """Within one level nothing is ever lost, so what the level started with must still be there at the checkpoint."""
    if start["current_level"].get("level_id") != checkpoint["current_level"].get("level_id"):
        return
    before, now = start.get("player") or {}, checkpoint.get("player") or {}
    if not before or not now:
        return
    lost = [FOUND_IN[key][0] for key in owned(before) if key not in owned(now)]
    lost += [key for key in MAX_LEVELS if now.get(key, 0) < before.get(key, 0)]
    if lost:
        yield UNUSUAL, "the level save has more than the checkpoint: %s" % ", ".join(lost)
    if checkpoint["misc"].get("time", 0) < start["misc"].get("time", 0):
        yield UNUSUAL, "the checkpoint is older than the start of its level"


def check_achievements(data):
    done = {a["name"]: bool(a["complete"]) for a in data.get("achievementCompletes") or []}
    for name in sorted(set(done) - set(ACHIEVEMENTS)):
        yield UNUSUAL, "unknown achievement %s" % name
    for name, (title, _, *count) in ACHIEVEMENTS.items():
        if not count or name not in done:
            continue
        value, target = count[0](data), count[1]
        if done[name] and value < target:
            yield UNUSUAL, "%s is unlocked, but only %d of %d are counted" % (title, value, target)
        if not done[name] and value >= target:
            yield IMPOSSIBLE, "%s is locked, but %d of %d are counted" % (title, value, target)
    if done.get("COMPLETE_GAME_HARD") and not done.get("COMPLETE_GAME"):
        yield IMPOSSIBLE, "Epic Tier 3 Engineer is unlocked, but Redemption is not"
    for key, value in data.items():
        if key == "achievementCompletes" or key == "levelCompletes":
            continue
        if any(v < 0 for v in (value if isinstance(value, list) else [value])):
            yield IMPOSSIBLE, "%s is negative" % key
    if data.get("meleeKills", 0) > slot_of("weaponKills", SAW)(data):
        yield IMPOSSIBLE, "more saw kills in meleeKills than in weaponKills[%d]" % SAW
    if data.get("enemyHits") and data.get("weaponHits") and data["enemyHits"][7:9] != data["weaponHits"][:2]:
        yield IMPOSSIBLE, "enemyHits[7..8] and weaponHits[0..1] differ, but the game keeps them in the same place"


def well_formed(path):
    with open(path, "rb") as f:
        for message in sbin.verify_data(f.read()).errors:
            yield IMPOSSIBLE, "damaged: %s" % message


def check(folder):
    """[(file or slot name, [(IMPOSSIBLE or UNUSUAL, message)])] for every save in the folder."""
    results = []

    def add(name, findings):
        results.append((name, sorted(findings)))  # impossible first

    def load(name, checker):
        path = os.path.join(folder, name)
        findings = list(well_formed(path)) if os.path.isfile(path) else None
        data = None
        if findings == []:
            data = read(path)
            findings += checker(data)
        if findings is not None:
            add(name, findings)
        return data

    settings = load("settings.sb", lambda data: ()) or {}
    load("AchievementsSave.sb", check_achievements)
    for slot in range(3):
        load("%02d_SurvivalSave.sb" % slot, check_survival)  # an unused slot can have one too
        if not settings.get("profile%02d_active" % slot):
            continue
        start = load("%02d_LevelSave.sb" % slot, lambda data: check_save(data, "new_level"))
        checkpoint = load("%02d_CheckpointSave.sb" % slot, lambda data: check_save(data, "checkpoint"))
        if start and checkpoint:
            findings = list(check_pair(start, checkpoint))
            if findings:
                add("slot %d" % (slot + 1), findings)
        elif not start and not checkpoint and not any(name in ("%02d_LevelSave.sb" % slot, "%02d_CheckpointSave.sb" % slot) for name, _ in results):
            add("slot %d" % (slot + 1), [(IMPOSSIBLE, "is in use, but has no save files")])
    return results


def check_lines(results):
    lines, total = [], {IMPOSSIBLE: 0, UNUSUAL: 0}
    for name, findings in results:
        lines.append("%s: %s" % (name, "ok" if not findings else ""))
        for severity, message in findings:
            total[severity] += 1
            lines.append("  %-11s %s" % (severity, message))
    lines = [line.rstrip() for line in lines]
    return lines + ["", "%d impossible, %d unusual" % (total[IMPOSSIBLE], total[UNUSUAL])], total[IMPOSSIBLE]


def summary(folder, show_all=False):
    achievements = read(os.path.join(folder, "AchievementsSave.sb"))
    lines, done = achievement_lines(achievements, show_all) if achievements else (["Achievements: none recorded yet"], {})
    settings = read(os.path.join(folder, "settings.sb")) or {}
    lines += ["", "Save slots:"]
    for i in range(3):
        lines += slot_lines(folder, i, settings.get("profile%02d_active" % i), done)
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", nargs="?", help="userdata folder, or the folder with the .sb files")
    parser.add_argument("--all", action="store_true", help="list every achievement, not only the missing ones")
    parser.add_argument("--check", action="store_true", help="look for values that do not make sense")
    args = parser.parse_args(argv)
    try:
        folder = find_saves(args.folder or default_folder())
        if args.check:
            lines, impossible = check_lines(check(folder))
            print("\n".join(lines))
            return 1 if impossible else 0
        print("\n".join(summary(folder, args.all)))
    except sbin.Problem as e:
        print("save.py: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
