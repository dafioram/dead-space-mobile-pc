"""Verify macOS dylib bundling names SDL3 for sdl2-compat's @loader_path/libSDL3.dylib dlopen."""
import contextlib
import importlib.util
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch


TOOLS = Path(__file__).resolve().parents[1] / "tools"
spec = importlib.util.spec_from_file_location("bundle_macos_dylibs", TOOLS / "bundle_macos_dylibs.py")
bundler = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bundler)


class MacosDylibBundlingTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.brew = self.root / "homebrew"
        self.brew_lib = self.brew / "lib"
        self.brew_lib.mkdir(parents=True)

        self.sdl2_real = self.brew / "Cellar/sdl2-compat/2.32.74/lib/libSDL2-2.0.0.dylib"
        self.sdl2_real.parent.mkdir(parents=True)
        self.sdl2_real.write_bytes(b"synthetic-sdl2-compat")
        (self.brew / "Cellar/sdl2-compat/2.32.74/LICENSE.txt").write_text("sdl2-compat license", encoding="utf-8")

        self.sdl3_real = self.brew / "Cellar/sdl3/3.4.0/lib/libSDL3.0.dylib"
        self.sdl3_real.parent.mkdir(parents=True)
        self.sdl3_real.write_bytes(b"synthetic-sdl3")
        (self.brew / "Cellar/sdl3/3.4.0/LICENSE.txt").write_text("sdl3 license", encoding="utf-8")

        self.binary = self.root / "build/deadspace"
        self.binary.parent.mkdir(parents=True)
        self.binary.write_bytes(b"synthetic-deadspace")

    def _run_bundle(self):
        lib_dir = self.root / "out/lib"
        lic_dir = self.root / "out/licenses"
        deps_by_path = {
            self.binary.resolve(): [str(self.sdl2_real), "/usr/lib/libSystem.B.dylib"],
        }
        commands = []

        def fake_otool_deps(path):
            p = Path(path).resolve()
            return list(deps_by_path.get(p, ["/usr/lib/libSystem.B.dylib"]))

        def fake_run(cmd, check=False):
            commands.append(cmd)
            if cmd[0] == "install_name_tool" and cmd[1] == "-change":
                _, _, old, new, target = cmd
                t = Path(target).resolve()
                deps_by_path[t] = [new if d == old else d for d in deps_by_path.get(t, [])]
            elif cmd[0] == "install_name_tool" and cmd[1] == "-id":
                _, _, new_id, target = cmd
                t = Path(target).resolve()
                deps_by_path[t] = [new_id, "/usr/lib/libSystem.B.dylib"]

        with patch.object(bundler, "SEARCH_LIB_DIRS", (self.brew_lib,)), \
                patch.object(bundler, "otool_deps", side_effect=fake_otool_deps), \
                patch.object(bundler, "otool_rpaths", return_value=[]), \
                patch.object(bundler.subprocess, "run", side_effect=fake_run), \
                contextlib.redirect_stdout(io.StringIO()):
            bundler.bundle(self.binary, lib_dir, lic_dir)
        return lib_dir, lic_dir, commands

    def test_sdl2_compat_bundles_libSDL3_dylib_directly(self):
        (self.brew_lib / "libSDL3.dylib").write_bytes(b"synthetic-sdl3-unversioned")
        lib_dir, lic_dir, commands = self._run_bundle()

        self.assertTrue((lib_dir / "libSDL2-2.0.0.dylib").is_file())
        self.assertTrue((lib_dir / "libSDL3.dylib").is_file())
        self.assertFalse((lib_dir / "libSDL3.dylib").is_symlink())
        self.assertFalse((lib_dir / "libSDL3.0.dylib").exists())
        self.assertTrue((lic_dir / "sdl2-compat/LICENSE.txt").is_file())
        self.assertIn(
            ["install_name_tool", "-id", "@loader_path/libSDL3.dylib", str((lib_dir / "libSDL3.dylib").resolve())],
            commands,
        )

    def test_sdl2_compat_falls_back_to_versioned_sdl3_named_libSDL3_dylib(self):
        # Even when only libSDL3.0.dylib is present in Homebrew lib/, bundle it as libSDL3.dylib.
        (self.brew_lib / "libSDL3.0.dylib").write_bytes(self.sdl3_real.read_bytes())
        lib_dir, _, _ = self._run_bundle()

        self.assertTrue((lib_dir / "libSDL3.dylib").is_file())
        self.assertEqual((lib_dir / "libSDL3.dylib").read_bytes(), b"synthetic-sdl3")
        self.assertFalse((lib_dir / "libSDL3.0.dylib").exists())

    def test_sdl2_compat_missing_sdl3_fails_loudly(self):
        with self.assertRaises(FileNotFoundError):
            self._run_bundle()


if __name__ == "__main__":
    unittest.main()
