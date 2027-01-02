"""Synthetic tests for game files put next to the executable (src/drop_in_import.cpp).

The probe runs the same import step as a normal start, without SDL or the game. All archives are generated
in temporary directories; no retail assets are used.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_ipa_import import build_zip, minimal_arm32_elf, valid_ipa_members

IMPORTER = None
OK, APK_FAILED, IPA_FAILED, DROP_IN_IPA_FAILED = 0, 10, 20, 30


class DropInImportTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="deadspace-drop-in-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.base = self.root / "game folder"
        self.base.mkdir()
        self.gamedata = self.base / "gamedata"
        self.ios = self.gamedata / "ios_assets"

    def apk(self, name="game.apk", tag="a", folder=None):
        path = (folder or self.base) / name
        build_zip(path, [("lib/armeabi/libDeadSpace.so", minimal_arm32_elf()),
                         ("assets/published/sample", tag.encode())])
        return path

    def ipa(self, name="game.ipa", tag="v1", folder=None):
        path = (folder or self.base) / name
        build_zip(path, valid_ipa_members(tag))
        return path

    def start(self, *options, expect=OK):
        result = subprocess.run([IMPORTER, "--drop-in", f"{self.base}/", *map(str, options)],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, expect, result.stdout + result.stderr)
        return result.stdout

    def snapshot(self):
        return {p.relative_to(self.base): (p.read_bytes(), p.stat().st_mtime_ns)
                for p in self.base.rglob("*") if p.is_file()}

    def sample(self):
        return (self.gamedata / "assets/published/sample").read_text()

    def ipa_tag(self):
        return (self.ios / "published/models/burst_rifle.bin").read_text()

    def assert_nothing_imported(self):
        self.assertFalse(self.gamedata.exists())

    def test_fresh_folder_with_both_imports_apk_then_ipa(self):
        self.apk()
        self.ipa()
        log = self.start()
        self.assertTrue((self.gamedata / "libDeadSpace.so").is_file())
        self.assertEqual((self.sample(), self.ipa_tag()), ("a", "burst-v1"))
        self.assertLess(log.index("importing game data"), log.index("importing iOS/iPad assets"))

    def test_apk_alone_still_works(self):
        self.apk()
        self.start()
        self.assertEqual(self.sample(), "a")
        self.assertFalse(self.ios.exists())

    def test_adding_an_ipa_later_leaves_game_data_and_saves_alone(self):
        self.apk("game.apk")
        self.start()
        (self.base / "game.apk").unlink()
        saves = self.base / "userdata/data"
        saves.mkdir(parents=True)
        (saves / "00_LevelSave.sb").write_bytes(b"synthetic save")
        self.ipa()
        before = self.snapshot()
        self.start()
        self.assertEqual(self.ipa_tag(), "burst-v1")
        after = self.snapshot()
        self.assertEqual({k: after[k] for k in before}, before)
        self.assertTrue(all(k.parts[:2] == ("gamedata", "ios_assets") for k in after.keys() - before.keys()))

    def test_existing_game_data_does_not_take_another_apk_with_the_ipa(self):
        self.apk(tag="installed")
        self.start()
        self.apk(tag="other")
        self.ipa()
        self.start()
        self.assertEqual((self.sample(), self.ipa_tag()), ("installed", "burst-v1"))

    def test_ipa_without_any_game_is_not_imported(self):
        self.ipa()
        self.assertNotIn("importing", self.start())
        self.assert_nothing_imported()

    def test_ipa_is_not_imported_when_the_apk_fails(self):
        (self.base / "game.apk").write_bytes(b"not a zip")
        self.ipa()
        self.start(expect=APK_FAILED)
        self.assertFalse(self.ios.exists())

    def test_extension_case_does_not_matter(self):
        for apk, ipa in (("GAME.APK", "GAME.IPA"), ("Game.Apk", "Game.iPa")):
            with self.subTest(apk=apk):
                self.apk(apk)
                self.ipa(ipa)
                self.start()
                self.assertEqual((self.sample(), self.ipa_tag()), ("a", "burst-v1"))
            self.setUp()

    def test_first_file_by_name_is_used(self):
        for name in ("c", "a", "b"):
            self.apk(f"{name}.apk", tag=name)
            self.ipa(f"{name}.ipa", tag=name)
        self.start()
        self.assertEqual((self.sample(), self.ipa_tag()), ("a", "burst-a"))

    def test_folders_and_hidden_files_are_skipped(self):
        for extension in ("apk", "ipa"):
            (self.base / f"a.{extension}").mkdir()
            (self.base / f"._game.{extension}").write_bytes(b"macOS metadata, not an archive")
            (self.base / f"b.{extension}.part").write_bytes(b"unfinished download")
        self.apk()
        self.ipa()
        self.start()
        self.assertEqual((self.sample(), self.ipa_tag()), ("a", "burst-v1"))

    def test_staged_assets_are_not_imported_again(self):
        self.apk()
        self.ipa()
        self.start()
        self.ipa(tag="v2")
        self.assertNotIn("importing", self.start())
        self.assertEqual(self.ipa_tag(), "burst-v1")
        # both archives can be deleted afterwards
        (self.base / "game.apk").unlink()
        (self.base / "game.ipa").unlink()
        before = self.snapshot()
        self.assertNotIn("importing", self.start())
        self.assertEqual(self.snapshot(), before)

    def test_any_existing_ios_assets_folder_counts_as_staged(self):
        self.apk()
        self.start()
        self.ios.mkdir()
        self.ipa()
        self.assertNotIn("importing", self.start())
        self.assertEqual(list(self.ios.iterdir()), [])

    def test_game_dir_and_assets_never_scan(self):
        self.apk()
        self.ipa()
        other = self.root / "other"
        for options in (("--game-dir", other), ("--assets", other)):
            self.assertNotIn("importing", self.start(*options))
            self.assert_nothing_imported()
            self.assertFalse(other.exists())

    def test_explicit_apk_does_not_pick_up_an_ipa(self):
        chosen = self.apk("chosen.apk", tag="chosen", folder=self.root)
        self.apk(tag="beside")
        self.ipa()
        self.start("--apk", chosen)
        self.assertEqual(self.sample(), "chosen")
        self.assertFalse(self.ios.exists())
        self.start()  # the next plain start adds it
        self.assertEqual(self.ipa_tag(), "burst-v1")

    def test_explicit_ipa_wins_over_the_one_beside(self):
        self.apk()
        self.start()
        self.ipa(tag="beside")
        self.start("--ipa", self.ipa("chosen.ipa", tag="chosen", folder=self.root))
        self.assertEqual(self.ipa_tag(), "burst-chosen")

    def test_bad_optional_ipa_is_reported_apart_from_a_requested_one(self):
        self.apk()
        bad = self.base / "game.ipa"
        bad.write_bytes(b"not a zip")
        reason = self.start(expect=DROP_IN_IPA_FAILED).split("last_error=")[1].strip()
        self.assertTrue(reason)  # shown to the player
        self.assertFalse(reason.endswith("."))
        self.assertEqual(self.sample(), "a")
        self.assertFalse(self.ios.exists())
        self.start("--ipa", bad, expect=IPA_FAILED)
        self.assertFalse(self.ios.exists())
        self.ipa()  # replaced with a good one
        self.assertEqual(self.start().split("last_error=")[1].strip(), "")
        self.assertEqual(self.ipa_tag(), "burst-v1")

    def test_non_ascii_folder_and_file_names(self):
        self.base = self.root / "Jeux d\u2019\u00e9t\u00e9 \u30b2\u30fc\u30e0"
        self.base.mkdir()
        self.gamedata = self.base / "gamedata"
        self.ios = self.gamedata / "ios_assets"
        self.apk("\u30b2\u30fc\u30e0.apk")
        self.ipa("\u00e9t\u00e9.ipa")
        self.start()
        self.assertEqual((self.sample(), self.ipa_tag()), ("a", "burst-v1"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--importer", type=Path, required=True)
    args, remaining = parser.parse_known_args()
    IMPORTER = str(args.importer.resolve())
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
