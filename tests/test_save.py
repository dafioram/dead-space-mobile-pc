#!/usr/bin/env python3
"""Tests for tools/save.py. The save folder is built here from scratch: no game file and no real save is used."""
import contextlib
import io
import os
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(os.path.dirname(HERE), "tools")]
import save  # noqa: E402
from test_sbin import Db  # noqa: E402


def ints(db, values):
    return db.add(2, db.array_body(5, len(values), struct.pack("<%di" % len(values), *values)))


def achievements(complete, counters=(), arrays=()):
    db = Db()
    root = db.reserve()
    rows = [db.add(1, db.dict_body([("name", 13, name), ("complete", 9, value)])) for name, value in complete.items()]
    table = db.add(2, db.array_body(15, len(rows), struct.pack("<%dI" % len(rows), *rows)))
    entries = [("achievementCompletes", 17, table)] + [(key, 5, value) for key, value in counters]
    entries += [(key, 17, ints(db, values)) for key, values in arrays]
    db.put(root, 1, db.dict_body(entries))
    return db.build()


def slot_save(level, time, difficulty="HARD", completed=0, other_gun=0, plus=0):
    db = Db()
    root, misc, current = db.reserve(), db.reserve(), db.reserve()
    db.put(root, 1, db.dict_body([("misc", 15, misc), ("current_level", 15, current)]))
    db.put(misc, 1, db.dict_body([("difficulty", 13, difficulty), ("time", 5, time), ("gameCompleted", 9, completed),
                                  ("nonPlasmaCutterUsed", 9, other_gun), ("plus", 9, plus)]))
    db.put(current, 1, db.dict_body([("level_id", 13, level)]))
    return db.build()


def full_save(kind="checkpoint", level="03_water_02", player=(), misc=(), weapons=(), items=(), credits=100,
              bench=(), cheat=0, objectives=(), actors=(), flags=0):
    """A believable slot save (Chapter 7, everything found up to there); the arguments change single values."""
    db = Db()
    root = db.reserve()
    item = db.struct_def("item", [("type", 13, 0), ("count", 5, 4)])
    owned = {"plasmacutter": (12, 1, 1), "ripper": (8, 1, 0), "linegun": (5, 1, 0), "corer": (0, 0, 0), "stasis": (1, 1, 0)}
    owned.update(weapons)
    guns = [(name, 15, db.add(1, db.dict_body([("clip", 6, clip), ("available", 9, have), ("current", 9, hand)])))
            for name, (clip, have, hand) in owned.items()]
    stacks = items or [("AMMO_PLASMA_CUTTER", 15), ("AMMO_PLASMA_CUTTER", 3), ("AMMO_RIPPER", 7)]
    rows = b"".join(struct.pack("<Hxxi", db.s(kind_), count) for kind_, count in stacks)
    inventory = db.add(1, db.dict_body([("credits", 5, credits), ("nodes", 5, 1),
                                        ("items", 17, db.add(2, db.array_body(16, len(stacks), rows, item)))]))
    values = {"upgrade_level_rig": (6, 1), "upgrade_level_health": (6, 1), "upgrade_level_o2": (6, 0), "hp": (10, 225.0),
              "telekinesis_available": (9, 1), "plasmasaw_available": (9, 1), "tutorial_flags": (5, flags)}
    for key, value in dict(player).items():
        values[key] = (values[key][0], value)
    person = db.add(1, db.dict_body([("weapons", 15, db.add(1, db.dict_body(guns))), ("inventory", 15, inventory)]
                                    + [(key, typ, value) for key, (typ, value) in values.items()]))
    bought = [["CAP1", "DMG2", "DMG1"], [], [], [], [], ["HP1"]]
    for index, nodes in dict(bench).items():
        bought[index] = nodes
    lists = [db.add(2, db.array_body(13, len(b), b"".join(struct.pack("<H", db.s("BTN_" + n)) for n in b))) for b in bought]
    facts = {"difficulty": (13, "HARD"), "time": (5, 4000000), "gameCompleted": (9, 0), "nonPlasmaCutterUsed": (9, 1),
             "plus": (9, 0)}
    for key, value in dict(misc).items():
        facts[key] = (facts[key][0], value)
    current = [("cheat_game", 9, cheat), ("savetype", 13, kind)] + ([] if level is None else [("level_id", 13, level)])
    records = lambda states: db.add(1, db.dict_body([(name, 15, db.add(1, db.dict_body([("state", 5, state)])))
                                                     for name, state in dict(states).items()]))
    db.put(root, 1, db.dict_body([
        ("objectives", 15, records(objectives)), ("actors", 15, records(actors)), ("player", 15, person), ("current_level", 15, db.add(1, db.dict_body(current))),
        ("misc", 15, db.add(1, db.dict_body([(key, typ, value) for key, (typ, value) in facts.items()]))),
        ("bench_purchases", 17, db.add(2, db.array_body(17, len(lists), struct.pack("<%di" % len(lists), *lists))))]))
    return db.build()


def settings(*active):
    db = Db()
    db.add(1, db.dict_body([("profile%02d_active" % i, 9, value) for i, value in enumerate(active)]))
    return db.build()


class SaveTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.userdata = tmp.name
        self.folder = os.path.join(tmp.name, save.SAVE_DIR)
        os.makedirs(self.folder)

    def write(self, name, data):
        with open(os.path.join(self.folder, name), "wb") as f:
            f.write(data)

    def run_tool(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = save.main(list(args) or [self.userdata])
        return code, out.getvalue(), err.getvalue()

    def test_lists_missing_achievements_with_progress(self):
        self.write("AchievementsSave.sb", achievements(
            {"KILL_WITH_CORER_30": 0, "COMPLETE_GAME": 1, "STASIS_HIT_50": 0, "STOMP_KILL_SLASHER_20": 0,
             "CREDITS_SPENT_100K": 0, "PLASMA_SAW_BRUTE": 0, "NEW_ONE": 0},
            [("creditsSpent", 250000)],
            [("weaponKills", [0, 0, 9, 9, 9, 9, 4]), ("weaponHits", [77, 12, 0, 0, 0, 0, 0]),
             ("enemyStomps", [0, 15, 0, 7, 0, 0, 0, 0, 0])]))
        code, out, _ = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn("Achievements: 1 of 7", out)
        self.assertIn("30 kills with the Corer  (4 of 30)", out)
        self.assertIn("use Stasis on 50 enemies  (12 of 50)", out)
        self.assertIn("50 stomp kills  (22 of 50)", out)
        self.assertIn("(100000 of 100000)", out)  # never more than the target
        self.assertRegex(out, r"Brutal .*allowed\)\n")  # nothing to count
        self.assertIn("NEW_ONE", out)  # an unknown id is still listed
        self.assertNotIn("Redemption", out)
        self.assertRegex(self.run_tool(self.userdata, "--all")[1], r"\[x\] Redemption")

    def test_counters_not_recorded_yet_are_zero(self):
        self.write("AchievementsSave.sb", achievements({"KINESIS_HIT": 0, "KILL_WITH_RIPPER_30": 0}))
        out = self.run_tool()[1]
        self.assertIn("(0 of 50)", out)
        self.assertIn("(0 of 30)", out)

    def test_slots(self):
        hour = 3600 * 1000
        self.write("settings.sb", settings(1, 1, 0))
        self.write("00_LevelSave.sb", slot_save("03_water_01", hour, "DIFF_NIGHT"))
        self.write("00_CheckpointSave.sb", slot_save("03_water_02", hour + 90000, "DIFF_NIGHT", plus=1))
        self.write("01_CheckpointSave.sb", slot_save("05_tube_01", 3 * hour, completed=1, other_gun=1))
        self.write("02_LevelSave.sb", slot_save("01_gov_01", 0))  # left behind in a slot that is not in use
        code, out, _ = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn("none recorded yet", out)
        self.assertRegex(out, r"1  Chapter 7 +03_water_02 +Nightmare +1h 01m  New Game\+\n")
        self.assertRegex(out, r"2  Chapter 10 +05_tube_01 +Hard +3h 00m  finished before, too late for Speed Run, One Gun ruled out\n")
        self.assertRegex(out, r"3  empty\n")

    def test_shows_weapons_and_ammo(self):
        self.write("settings.sb", settings(1, 0, 0))
        self.write("00_CheckpointSave.sb", full_save())
        out = self.run_tool()[1]
        self.assertIn("     guns, loaded + spare: Plasma Cutter 12 + 18 (in hand), Ripper 8 + 7, Line Gun 5 + 0\n", out)
        self.assertIn("     other gear: Plasma Saw, Stasis, Kinesis\n", out)
        self.write("00_CheckpointSave.sb", full_save(weapons={"burst_rifle": (0, 1, 0)}))  # as in an iPad save
        self.assertIn("Line Gun 5 + 0, Heavy Pulse Rifle\n", self.run_tool()[1])
        nothing = {gun: (0, 0, 0) for gun in ("plasmacutter", "ripper", "linegun", "stasis")}
        self.write("00_CheckpointSave.sb", full_save(weapons=nothing, player={"telekinesis_available": 0, "plasmasaw_available": 0}))
        out = self.run_tool()[1]
        self.assertIn("     guns, loaded + spare: none\n", out)
        self.assertIn("     other gear: none\n", out)

    def survival(self, slot, **values):
        db = Db()
        root = db.reserve()
        best = db.add(1, db.dict_body([("endless_best_score", 5, values.pop("score", 100))]))
        db.put(root, 1, db.dict_body([(k, 5, v) for k, v in values.items()] + [("survival_survival_01", 15, best)]))
        self.write("%02d_SurvivalSave.sb" % slot, db.build())

    def test_shows_objectives_and_what_waits_from_survival(self):
        self.write("settings.sb", settings(1, 1, 0))
        self.write("00_CheckpointSave.sb", full_save(objectives=[("OBJ_1", 2), ("OBJ_2", 0), ("OBJ_3", 1)]))
        self.write("01_CheckpointSave.sb", full_save(objectives=[("OBJ_1", 2)]))
        self.survival(0, credits=12209, nodes=2)
        self.survival(1, credits=0, nodes=0)
        self.survival(2, credits=50, nodes=0)
        out = self.run_tool()[1]
        self.assertIn("     objectives: 1 of 3 done, active: OBJ_2\n     waiting from Survival: 12209 Credits, 2 Power Nodes\n", out)
        self.assertIn("     objectives: 1 of 1 done, active: none\n", out)
        self.assertIn("  3  empty\n     waiting from Survival: 50 Credits\n", out)
        self.assertEqual(out.count("waiting from Survival"), 2)

    def test_check_finds_unknown_states(self):
        self.checked(objectives=[("OBJ_1", 2), ("OBJ_2", 0)], actors=[("node", 3)], flags=0xFFFD)
        self.checked("impossible  objective OBJ_1 has the unknown state 3", objectives=[("OBJ_1", 3)])
        self.checked("impossible  pickup node has the unknown state 2", actors=[("node", 2)])
        self.checked("impossible  tutorial_flags has bits the game never sets (0x10002)", flags=0x10006)

    def test_check_survival_file(self):
        self.write("settings.sb", settings(1, 0, 0))
        self.survival(0, credits=-5, nodes=1, score=-1)
        code, out = self.run_tool(self.userdata, "--check")[:2]
        self.assertEqual(code, 1)
        for text in ("credits is negative (-5)", "survival_survival_01.endless_best_score is negative (-1)",
                     "slot 1:\n  impossible  is in use, but has no save files"):
            self.assertIn(text, out)

    def test_no_warning_for_achievements_already_earned(self):
        self.write("AchievementsSave.sb", achievements({"SPEED_RUN": 1, "KILL_BOSS_PLASMA_CUTTER": 1}))
        self.write("settings.sb", settings(1, 0, 0))
        self.write("00_CheckpointSave.sb", slot_save("05_tube_01", 9000000, other_gun=1))
        self.assertRegex(self.run_tool()[1], r"1  Chapter 10 +05_tube_01 +Hard +2h 30m\n")
        self.write("00_CheckpointSave.sb", full_save(level="", misc={"gameCompleted": 1}))
        self.assertRegex(self.run_tool()[1], r"1  Finished +Hard +1h 06m\n")

    def test_accepts_the_folder_with_the_files_and_changes_nothing(self):
        data = settings(0, 0, 0)
        self.write("settings.sb", data)
        self.assertEqual(self.run_tool(self.folder)[0], 0)
        self.assertEqual(os.listdir(self.folder), ["settings.sb"])
        with open(os.path.join(self.folder, "settings.sb"), "rb") as f:
            self.assertEqual(f.read(), data)

    def test_errors_are_short(self):
        code, _, err = self.run_tool()
        self.assertEqual((code, err.count("\n")), (1, 1))
        self.assertIn("no save files", err)
        self.write("settings.sb", b"not a save")
        code, _, err = self.run_tool()
        self.assertEqual((code, err.count("\n")), (1, 1))

    def checked(self, *findings, level_save=None, **changes):
        """Check one slot built by full_save(**changes); every text in findings must be reported, and nothing else."""
        self.write("settings.sb", settings(1, 0, 0))
        self.write("00_LevelSave.sb", full_save("new_level", **(changes if level_save is None else level_save)))
        self.write("00_CheckpointSave.sb", full_save(**changes))
        code, out, _ = self.run_tool(self.userdata, "--check")
        reported = {line.strip() for line in out.splitlines() if line.startswith("  ")}
        for text in findings:
            self.assertTrue(any(text in line for line in reported), "%r not in\n%s" % (text, out))
        self.assertEqual(len(reported), len(findings), out)
        self.assertEqual(code, int(any(line.startswith("impossible") for line in reported)), out)

    def test_check_accepts_believable_saves(self):
        self.checked()
        self.checked(bench={5: ["HP1", "BLANK1", "BLANK2", "HP2"]}, player={"upgrade_level_health": 2, "hp": 250.0})
        self.checked(level="01_gov_02", misc={"plus": 1, "gameCompleted": 1}, weapons={"corer": (1, 1, 0)})  # New Game+
        self.checked(level="", misc={"gameCompleted": 1})  # finished, New Game+ not started yet
        self.checked(level=None, misc={"gameCompleted": 1})
        self.checked(level="02_mines_01", weapons={"linegun": (0, 0, 0)})

    def test_check_finds_impossible_values(self):
        self.checked("Corer: 5 rounds loaded, but it holds 1", "has the Corer", weapons={"corer": (5, 1, 0)})
        self.checked("1 health upgrades bought at the Bench, but the level is 4", player={"upgrade_level_health": 4})
        self.checked("upgrade_level_rig is 9", player={"upgrade_level_rig": 9})
        self.checked("health is 5000 (at most 225", player={"hp": 5000.0})
        self.checked("weapons are in hand", weapons={"ripper": (8, 1, 1)})
        self.checked("an ammo stack of 99", items=[("AMMO_RIPPER", 99)])
        self.checked("unknown item AMMO_BURST", items=[("AMMO_BURST", 1)])
        self.checked("credits is negative", credits=-1)
        self.checked("unknown level '99_x'", level="99_x")
        self.checked("unknown level None", level=None)
        self.checked("unknown level ''", level="")
        self.checked("unknown difficulty 'HARDER'", misc={"difficulty": "HARDER"})
        self.checked("never finished", misc={"plus": 1})

    def test_check_follows_the_bench_trees(self):
        self.checked("Ripper: Bench upgrade DMG3 was bought without", bench={1: ["CAP1", "DMG3"]})
        self.checked("Ripper: there is no Bench upgrade WID1", bench={1: ["WID1"]})
        self.checked("Ripper: Bench upgrade CAP1 was bought twice", bench={1: ["CAP1", "CAP1"]})
        self.checked(bench={1: ["DUR1", "CAP1"]})  # the order in the list does not matter

    def test_check_finds_level_jumps(self):
        self.checked("debug option", cheat=1)
        self.checked("reached Chapter 7 with only 0h 01m", misc={"time": 60000})
        self.checked("is past Chapter 2 without the Stasis Module", weapons={"stasis": (0, 0, 0)})
        self.checked("has the Line Gun, which is found in Chapter 6", level="02_mines_01")
        self.checked("5 ammo stacks, but there is room for 2", items=[("AMMO_PLASMA_CUTTER", 15)] * 5)

    def test_check_compares_the_two_files_of_a_slot(self):
        self.checked("has more than the checkpoint: Corer", "has the Corer", level_save={"weapons": {"corer": (1, 1, 0)}})
        self.checked("the checkpoint is older", level_save={"misc": {"time": 5000000}})
        self.checked(level_save={"level": "03_water_01", "misc": {"time": 5000000}})  # different levels: no comparison

    def test_check_achievements(self):
        def report(*args):
            self.write("AchievementsSave.sb", achievements(*args))
            return self.run_tool(self.userdata, "--check")

        self.assertEqual(report({"KILL_WITH_CORER_30": 0}, (), [("weaponKills", [0, 0, 0, 0, 0, 0, 4])])[0], 0)
        code, out, _ = report({"KILL_WITH_CORER_30": 0}, (), [("weaponKills", [0, 0, 0, 0, 0, 0, 30])])
        self.assertEqual(code, 1)
        self.assertIn("Hardcorer is locked, but 30 of 30", out)
        code, out, _ = report({"KINESIS_HIT": 1})
        self.assertEqual(code, 0)
        self.assertIn("unusual     Armstrong is unlocked, but only 0 of 50", out)
        self.assertIn("same place", report({}, (), [("enemyHits", [0] * 9), ("weaponHits", [0, 5, 0, 0, 0, 0, 0])])[1])
        self.assertIn("Redemption is not", report({"COMPLETE_GAME_HARD": 1, "COMPLETE_GAME": 0})[1])
        self.assertIn("more saw kills", report({}, [("meleeKills", 3)])[1])

    def test_check_reports_damage_and_missing_files(self):
        self.write("settings.sb", settings(1, 0, 0))
        self.assertIn("slot 1:\n  impossible  is in use, but has no save files", self.run_tool(self.userdata, "--check")[1])
        data = bytearray(full_save())
        data[data.index(b"DATA") + 40] ^= 1
        self.write("00_CheckpointSave.sb", bytes(data))
        code, out, _ = self.run_tool(self.userdata, "--check")
        self.assertEqual(code, 1)
        self.assertIn("impossible  damaged: ", out)

    def test_table_covers_all_forty(self):
        self.assertEqual(len(save.ACHIEVEMENTS), 40)
        self.assertEqual(len({entry[0] for entry in save.ACHIEVEMENTS.values()}), 40)


if __name__ == "__main__":
    unittest.main()
