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
        self.assertRegex(out, r"1  Chapter 7 +Nightmare +1h 01m  New Game\+\n")
        self.assertRegex(out, r"2  Chapter 10 +Hard +3h 00m  finished before, too late for Speed Run, One Gun ruled out\n")
        self.assertRegex(out, r"3  empty\n")

    def test_no_warning_for_achievements_already_earned(self):
        self.write("AchievementsSave.sb", achievements({"SPEED_RUN": 1, "KILL_BOSS_PLASMA_CUTTER": 1}))
        self.write("settings.sb", settings(1, 0, 0))
        self.write("00_CheckpointSave.sb", slot_save("05_tube_01", 9000000, other_gun=1))
        self.assertRegex(self.run_tool()[1], r"1  Chapter 10 +Hard +2h 30m\n")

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

    def test_table_covers_all_forty(self):
        self.assertEqual(len(save.ACHIEVEMENTS), 40)
        self.assertEqual(len({entry[0] for entry in save.ACHIEVEMENTS.values()}), 40)


if __name__ == "__main__":
    unittest.main()
