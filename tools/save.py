#!/usr/bin/env python3
"""Summary of a Dead Space save folder: missing achievements with their progress, and what each save slot holds.
Read-only: it never writes to a save. The file format is handled by sbin.py; its `set` command edits single values.

usage:
  save.py [FOLDER] [--all]

FOLDER is a userdata folder (the default is the one next to a local build), or the folder with the .sb files itself.
--all lists every achievement, not only the missing ones.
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


STASIS, CUTTER, RIPPER, LINE_GUN, CORER = 1, 3, 4, 5, 6  # WeaponType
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


def slot_line(folder, slot, active, done):
    if not active:
        return "  %d  empty" % (slot + 1)
    saves = [read(os.path.join(folder, "%02d_%s.sb" % (slot, kind))) for kind in ("CheckpointSave", "LevelSave")]
    saves = [s for s in saves if s]
    if not saves:
        return "  %d  in use, but its save files are missing" % (slot + 1)
    save = max(saves, key=lambda s: s.get("misc", {}).get("time", 0))  # the checkpoint if they are equal
    misc, level = save.get("misc", {}), save.get("current_level", {}).get("level_id")
    time = misc.get("time", 0)
    notes = []
    if misc.get("plus"):
        notes.append("New Game+")
    if misc.get("gameCompleted"):
        notes.append("finished before")
    # Neither is reset by New Game+, only by deleting the slot.
    if not done.get("SPEED_RUN") and time > SPEED_RUN_MS:
        notes.append("too late for Speed Run")
    if not done.get("KILL_BOSS_PLASMA_CUTTER") and misc.get("nonPlasmaCutterUsed"):
        notes.append("One Gun ruled out")
    difficulty = misc.get("difficulty")
    return ("  %d  %-11s %-10s %8s  %s" % (slot + 1, LEVELS.get(level, level), DIFFICULTIES.get(difficulty, difficulty),
                                           play_time(time), ", ".join(notes))).rstrip()


def summary(folder, show_all=False):
    achievements = read(os.path.join(folder, "AchievementsSave.sb"))
    lines, done = achievement_lines(achievements, show_all) if achievements else (["Achievements: none recorded yet"], {})
    settings = read(os.path.join(folder, "settings.sb")) or {}
    lines += ["", "Save slots:"]
    lines += [slot_line(folder, i, settings.get("profile%02d_active" % i), done) for i in range(3)]
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", nargs="?", help="userdata folder, or the folder with the .sb files")
    parser.add_argument("--all", action="store_true", help="list every achievement, not only the missing ones")
    args = parser.parse_args(argv)
    try:
        folder = find_saves(args.folder or default_folder())
        print("\n".join(summary(folder, args.all)))
    except sbin.Problem as e:
        print("save.py: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
