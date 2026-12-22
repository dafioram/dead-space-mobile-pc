"""Only import-only/argument-error paths of the real EXE. Never game execution."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile
from test_apk_import import arm_header
from test_ipa_import import build_zip, valid_ipa_members


class CliTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="deadspace-apk-cli-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.apk = self.root / "fixture.apk"
        self.dest = self.root / "game"

    def archive(self, mode="original"):
        with zipfile.ZipFile(self.apk, "w") as z:
            if mode == "reanimated":
                z.writestr("assets/game/libDeadSpace32.so", arm_header())
                z.writestr("assets/game/assets/published/sample", b"synthetic")
                z.writestr("assets/texture_hd/0123456789abcdef.ktx", b"synthetic ktx")
            elif mode == "arm64":
                z.writestr("lib/arm64-v8a/libdsr.so", arm_header().replace(b"ELF\x01", b"ELF\x02"))
                z.writestr("assets/published/sample", b"synthetic")
            else:
                z.writestr("lib/armeabi/libDeadSpace.so", arm_header())
                z.writestr("assets/published/sample", b"synthetic")

    def run_cli(self, args):
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        return subprocess.run([EXE, *map(str, args)], cwd=self.root, env=env, capture_output=True, timeout=15)

    def test_import_only_before_profile_and_debug_initialization(self):
        self.archive()
        result = self.run_cli(["--apk", self.apk, "--game-dir", self.dest, "--import-only"])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(b"no SDL", result.stdout)
        self.assertEqual((self.dest / "libDeadSpace.so").read_bytes(), arm_header())
        self.assertEqual({p.name for p in self.root.iterdir()}, {"fixture.apk", "game"})
        self.assertFalse((self.dest / "userdata").exists())

    def test_import_only_cannot_activate_crash_or_audio_flags(self):
        self.archive()
        for flag in ("--crash-test", "--dump-audio", "--exit-frame", "--data"):
            result = self.run_cli(["--import-only", "--apk", self.apk, "--game-dir", self.dest, flag])
            self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
            self.assertFalse(self.dest.exists())

    def test_help_still_wins_over_import_and_crash(self):
        result = self.run_cli(["--import-only", "--apk", self.apk, "--game-dir", self.dest, "--crash-test", "--help"])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(b"--game-dir", result.stdout)
        self.assertEqual(list(self.root.iterdir()), [])

    def test_reanimated_import_only_stages_nested_assets_and_hd_ktx(self):
        self.archive("reanimated")
        dest = self.root / "reanimated-game"
        result = self.run_cli(["--apk", self.apk, "--game-dir", dest, "--import-only"])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((dest / "assets/published/sample").read_bytes(), b"synthetic")
        self.assertEqual((dest / "texture_hd/0123456789abcdef.ktx").read_bytes(), b"synthetic ktx")
        self.assertTrue((dest / "atc_textures").exists())

    def test_arm64_only_refused_before_destination_writes(self):
        self.archive("arm64")
        result = self.run_cli(["--apk", self.apk, "--game-dir", self.root / "new-parent/game", "--import-only"])
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(b"ARM64", result.stdout)
        self.assertFalse((self.root / "new-parent").exists())

    def test_import_only_accepts_equals_syntax(self):
        self.archive()
        ipa = self.root / "my fixture.ipa"
        build_zip(ipa, valid_ipa_members())
        for number, args in enumerate((
                lambda d: [f"--apk={self.apk}", f"--ipa={ipa}", f"--game-dir={d}"],
                lambda d: ["--apk", self.apk, f"--ipa={ipa}", "--game-dir", d],   # as recomplauncher.json does
                lambda d: [f"--apk={self.apk}", "--ipa", ipa, f"--game-dir={d}"])):
            with self.subTest(number=number):
                dest = self.root / f"game {number}"
                result = self.run_cli([*args(dest), "--import-only"])
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual((dest / "libDeadSpace.so").read_bytes(), arm_header())
                self.assertTrue((dest / "ios_assets/published/maps/01_survival.scene.sb").is_file())

    def test_equals_syntax_keeps_everything_after_the_first_equals_sign(self):
        self.apk = self.root / "a=b.apk"
        self.archive()
        dest = self.root / "game=dir"
        result = self.run_cli([f"--apk={self.apk}", f"--game-dir={dest}", "--import-only"])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue((dest / "libDeadSpace.so").is_file())

    def test_missing_and_duplicate_file_options_exit_early_in_both_modes(self):
        self.archive()
        apk, dest = str(self.apk), str(self.dest)
        for args in ([f"--apk={apk}", f"--game-dir={dest}", "--ipa="],
                     ["--apk=", f"--game-dir={dest}"],
                     [f"--apk={apk}", "--game-dir="],
                     ["--apk", "--game-dir", dest],
                     ["--ipa", "a.ipa", "--ipa=b.ipa", "--game-dir", dest],
                     ["--ipa=a.ipa", "--ipa", "b.ipa", "--game-dir", dest],
                     [f"--apk={apk}", f"--apk={apk}", f"--game-dir={dest}"],
                     [f"--apk={apk}", f"--game-dir={dest}", "--game-dir", dest]):
            for mode in (["--import-only"], []):
                with self.subTest(args=args, mode=mode):
                    result = self.run_cli([*args, *mode])
                    self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
                    self.assertEqual([p.name for p in self.root.iterdir()], ["fixture.apk"])

    def test_normal_file_argument_conflicts_exit_early(self):
        for args in (["--game-dir"], ["--apk"], ["--game-dir", self.dest, "--assets", "elsewhere"],
                     ["--apk", self.apk, "--lib", "elsewhere"], [f"--game-dir={self.dest}", "--assets", "elsewhere"],
                     [f"--apk={self.apk}", "--lib", "elsewhere"], ["--ipa=a.ipa", "--assets", "elsewhere"]):
            result = self.run_cli(args)
            self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertEqual(list(self.root.iterdir()), [])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--executable", type=Path, required=True)
    args, remaining = parser.parse_known_args()
    EXE = str(args.executable.resolve())
    unittest.main(argv=[__file__, *remaining], verbosity=2)
