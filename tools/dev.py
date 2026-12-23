#!/usr/bin/env python3
"""Drive a running game in dev mode (see src/devmode.cpp for the command list).

CLI usage:
  dev.py start [--data DIR] [--fresh] [--level MAP] [-- extra game args]
      launches deadspace.exe with --dev devrun (log: devrun/game.log) and waits until ready
  dev.py send "cmd; cmd; ..." [--timeout S]
      runs the commands and prints their output once they have all finished
  dev.py status
      says whether the dev instance is running; if not, why (the crash report from its log)
  dev.py stop

Python helper usage:
  from dev import DevSession
  with DevSession(width=960, height=540, no_save=True) as s:
      s.wait_for_button("BTN_PLAY")
      s.tap_button("BTN_PLAY", wait_frames=30)
      s.shot("after_play")

send and status exit with code 3 as soon as the game is not running, so a script can stop at once.
"""
from dataclasses import dataclass
import os
import io
import random
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# DS_DEV=name runs a second, independent dev instance (its own command directory and profile)
DEV = os.path.join(ROOT, os.environ.get("DS_DEV", "devrun"))
OUT = os.path.join(DEV, "out.txt")
CMD = os.path.join(DEV, "cmd.txt")
PIDFILE = os.path.join(DEV, "pid.txt")


def out_size():
    return os.path.getsize(OUT) if os.path.exists(OUT) else 0


def read_from(pos):
    with open(OUT, "r", encoding="utf-8", errors="replace") as f:
        f.seek(pos)
        return f.read()


def pid_alive(pid):
    if not pid:
        return False
    if os.name == "nt":
        r = subprocess.run(["tasklist", "/FI", "PID eq %d" % pid, "/NH"], capture_output=True, text=True)
        return str(pid) in r.stdout
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


def find_default_exe():
    env = os.environ.get("DS_EXE")
    if env:
        return env
    exe_names = ("deadspace.exe", "deadspace") if os.name == "nt" else ("deadspace", "deadspace.exe")
    for sub in ("build-windows", "build", "build-linux", "build-macos", "."):
        for name in exe_names:
            cand = os.path.join(ROOT, sub, name)
            if os.path.isfile(cand):
                return cand
    return os.path.join(ROOT, "build", "deadspace.exe" if os.name == "nt" else "deadspace")


def find_default_game_dir():
    env = os.environ.get("DS_GAME_DIR")
    if env:
        return env
    for rel in ("build-windows/gamedata", "build/gamedata", "dist/gamedata"):
        cand = os.path.join(ROOT, rel)
        if os.path.isdir(cand):
            return cand
    return os.path.join(ROOT, "dist", "gamedata")


class DevSessionError(RuntimeError):
    """Raised when a DevSession command times out, fails, or the game exits unexpectedly."""


@dataclass
class ButtonInfo:
    addr: int
    name: str
    x: int
    y: int
    w: int
    h: int
    enabled: bool
    sub: int = 0
    visible: int = 1
    state: int = 0
    anim: int = 0

    @property
    def cx(self):
        return self.x + self.w * 0.5

    @property
    def cy(self):
        return self.y + self.h * 0.5

    @property
    def usable(self):
        return self.enabled and self.visible == 1 and self.w > 0 and self.h > 0


_BUTTON_LINE_RE = re.compile(
    r"^\s*([0-9a-fA-F]{8})\s+(\S+)\s+(-?\d+),(-?\d+)\s+(\d+)x(\d+)\s+"
    r"en=(\d+)(?:\s+sub=([0-9a-fA-F]+))?(?:\s+vis=(\d+))?(?:\s+st=(-?\d+))?(?:\s+a=([0-9a-fA-F]+))?"
)


def parse_buttons(text):
    """Parse the output of devmode's `buttons` command into {name: ButtonInfo}."""
    result = {}
    for line in (text or "").splitlines():
        m = _BUTTON_LINE_RE.match(line)
        if not m:
            continue
        btn = ButtonInfo(
            addr=int(m.group(1), 16),
            name=m.group(2),
            x=int(m.group(3)),
            y=int(m.group(4)),
            w=int(m.group(5)),
            h=int(m.group(6)),
            enabled=int(m.group(7)) != 0,
            sub=int(m.group(8), 16) if m.group(8) else 0,
            visible=int(m.group(9)) if m.group(9) is not None else 1,
            state=int(m.group(10)) if m.group(10) is not None else 0,
            anim=int(m.group(11), 16) if m.group(11) else 0,
        )
        prev = result.get(btn.name)
        if prev is None or (btn.usable and not prev.usable):
            result[btn.name] = btn
    return result


class DevSession:
    """Reusable Python context manager for driving a `--dev` game session cleanly.

    Handles launching deadspace with `--dev`, atomic `cmd.txt` writes, `sync`
    handshake polling against `out.txt`, button discovery/tapping, screenshots,
    and clean teardown. Pass `attach=True` to talk to an already-running dev
    directory (or a mock responder in tests) without spawning a process.
    """

    def __init__(
        self,
        dev_dir=None,
        exe=None,
        game_dir=None,
        data_dir=None,
        width=960,
        height=540,
        windowed=True,
        no_save=True,
        fps=60,
        level=None,
        extra_args=None,
        env=None,
        start_timeout=60.0,
        attach=False,
        cleanup_dev_dir=None,
    ):
        self._owns_temp_dir = dev_dir is None
        self.dev_dir = dev_dir or tempfile.mkdtemp(prefix="ds_dev_")
        self.cleanup_dev_dir = self._owns_temp_dir if cleanup_dev_dir is None else bool(cleanup_dev_dir)
        self.cmd_path = os.path.join(self.dev_dir, "cmd.txt")
        self.out_path = os.path.join(self.dev_dir, "out.txt")
        self.log_path = os.path.join(self.dev_dir, "game.log")
        self.exe = exe or find_default_exe()
        self.game_dir = game_dir or find_default_game_dir()
        self.data_dir = data_dir
        self.width = width
        self.height = height
        self.windowed = windowed
        self.no_save = no_save
        self.fps = fps
        self.level = level
        self.extra_args = list(extra_args or ())
        self.env = env
        self.start_timeout = start_timeout
        self.attach = attach
        self.proc = None

    def _out_size(self):
        return os.path.getsize(self.out_path) if os.path.exists(self.out_path) else 0

    def _read_from(self, pos):
        if not os.path.exists(self.out_path):
            return ""
        with open(self.out_path, "r", encoding="utf-8", errors="replace") as f:
            f.seek(pos)
            return f.read()

    def is_alive(self):
        if self.attach:
            return True
        return self.proc is not None and self.proc.poll() is None

    def build_command(self):
        cmd = [self.exe]
        if self.game_dir:
            cmd += ["--game-dir", self.game_dir]
        if self.data_dir:
            cmd += ["--data", self.data_dir]
        if self.no_save:
            cmd.append("--no-save")
        if self.windowed:
            cmd.append("--windowed")
        if self.width:
            cmd += ["--width", str(self.width)]
        if self.height:
            cmd += ["--height", str(self.height)]
        if self.fps:
            cmd += ["--fps", str(self.fps)]
        if self.level:
            cmd += ["--level", self.level]
        cmd += ["--dev", self.dev_dir, "--log", self.log_path]
        cmd += self.extra_args
        return cmd

    def start(self):
        os.makedirs(self.dev_dir, exist_ok=True)
        if self.attach:
            return self
        for p in (self.out_path, self.cmd_path, self.cmd_path + ".tmp"):
            if os.path.exists(p):
                os.remove(p)
        cmd = self.build_command()
        run_env = os.environ.copy()
        if self.env:
            run_env.update(self.env)
        self.proc = subprocess.Popen(
            cmd,
            cwd=os.path.dirname(self.exe) if os.path.isfile(self.exe) else ROOT,
            env=run_env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            stdin=subprocess.DEVNULL,
        )
        deadline = time.time() + self.start_timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise DevSessionError(f"game exited early with code {self.proc.returncode} (log: {self.log_path})")
            if os.path.exists(self.out_path) and "ready" in self._read_from(0):
                return self
            time.sleep(0.1)
        self.close()
        raise DevSessionError(f"timed out waiting {self.start_timeout}s for game dev mode ready")

    def close(self):
        if not self.attach and self.proc is not None:
            if self.proc.poll() is None:
                try:
                    tmp = self.cmd_path + ".tmp"
                    with open(tmp, "w", encoding="utf-8") as f:
                        f.write("quit\n")
                    os.replace(tmp, self.cmd_path)
                    self.proc.wait(timeout=5.0)
                except Exception:
                    pass
            if self.proc.poll() is None:
                try:
                    self.proc.terminate()
                    self.proc.wait(timeout=3.0)
                except Exception:
                    try:
                        self.proc.kill()
                    except Exception:
                        pass
            self.proc = None
        if self.cleanup_dev_dir and os.path.isdir(self.dev_dir):
            shutil.rmtree(self.dev_dir, ignore_errors=True)

    stop = close

    def __enter__(self):
        if not self.attach:
            self.start()
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    def send(self, cmds, timeout=30.0):
        """Send one or more dev commands and wait for `sync <tag>` completion."""
        if not self.is_alive():
            raise DevSessionError("dev session is not running")
        if isinstance(cmds, (list, tuple)):
            body = "\n".join(str(c) for c in cmds if str(c).strip())
        else:
            body = str(cmds).replace(";", "\n")

        # Wait for any previous command file to be consumed
        consume_deadline = time.time() + min(10.0, timeout)
        while os.path.exists(self.cmd_path):
            if not self.is_alive():
                raise DevSessionError("game exited while waiting to consume previous command")
            if time.time() > consume_deadline:
                raise DevSessionError("previous cmd.txt was not consumed by the game")
            time.sleep(0.02)

        tag = "%08x" % random.getrandbits(32)
        pos = self._out_size()
        tmp = self.cmd_path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            if body:
                f.write(body.rstrip("\n") + "\n")
            f.write(f"sync {tag}\n")
        os.replace(tmp, self.cmd_path)

        marker = f"done {tag}"
        deadline = time.time() + timeout
        while time.time() < deadline:
            text = self._read_from(pos)
            lines = text.splitlines()
            if marker in lines:
                return "\n".join(l for l in lines if l != marker)
            if not self.is_alive():
                raise DevSessionError(f"game exited during command {body!r}; output:\n{text}")
            time.sleep(0.02)
        raise DevSessionError(f"timed out after {timeout}s waiting for {marker}; partial output:\n{self._read_from(pos)}")

    def wait(self, frames=10, timeout=30.0):
        return self.send(f"wait {int(frames)}", timeout=timeout)

    def buttons(self, timeout=30.0):
        return parse_buttons(self.send("buttons", timeout=timeout))

    def wait_for_button(self, name, max_tries=40, step_frames=15, usable_only=False, timeout=30.0):
        for _ in range(max_tries):
            btns = self.buttons(timeout=timeout)
            btn = btns.get(name)
            if btn is not None and (not usable_only or btn.usable):
                return btn
            self.wait(step_frames, timeout=timeout)
        raise DevSessionError(f"button {name!r} did not appear after {max_tries} tries ({max_tries * step_frames} frames)")

    def tap(self, x, y, wait_frames=0, timeout=30.0):
        cmds = [f"tap {int(round(x))} {int(round(y))}"]
        if wait_frames > 0:
            cmds.append(f"wait {int(wait_frames)}")
        return self.send(cmds, timeout=timeout)

    def drag(self, x1, y1, x2, y2, frames=20, wait_frames=0, timeout=30.0):
        """Swipe from one point to another over `frames` frames, then wait `wait_frames` more."""
        frames = max(2, int(frames))
        return self.send([f"drag {int(round(x1))} {int(round(y1))} {int(round(x2))} {int(round(y2))} {frames}",
                          f"wait {frames + 2 + int(wait_frames)}"], timeout=timeout)

    def tap_button(self, name, wait_frames=0, max_tries=20, step_frames=10, usable_only=False, timeout=30.0):
        btn = self.wait_for_button(name, max_tries=max_tries, step_frames=step_frames,
                                   usable_only=usable_only, timeout=timeout)
        self.tap(btn.cx, btn.cy, wait_frames=wait_frames, timeout=timeout)
        return btn

    def press(self, key, hold_frames=3, wait_frames=0, timeout=30.0):
        cmds = [f"press {key} {int(hold_frames)}"]
        if wait_frames > 0:
            cmds.append(f"wait {int(wait_frames)}")
        return self.send(cmds, timeout=timeout)

    def type_text(self, text, wait_frames=0, timeout=30.0):
        cmds = [f"type {text}"]
        if wait_frames > 0:
            cmds.append(f"wait {int(wait_frames)}")
        return self.send(cmds, timeout=timeout)

    def report(self, timeout=30.0):
        return self.send("report", timeout=timeout)

    def shot(self, name, wait_frames=0, timeout=30.0):
        cmds = []
        if wait_frames > 0:
            cmds.append(f"wait {int(wait_frames)}")
        cmds.append(f"shot {name}")
        self.send(cmds, timeout=timeout)
        return os.path.join(self.dev_dir, f"{name}.png")


def dev_pid():
    try:
        return int(open(PIDFILE).read().strip() or 0)
    except (OSError, ValueError):
        return 0


def running():
    pid = dev_pid()
    return bool(pid) and pid_alive(pid)


def why_dead():
    """What happened to the dev instance, from its log."""
    if not dev_pid():
        return "GAME NOT RUNNING: no dev instance has been started (dev.py start / tools/devfresh.sh)."
    msg = "GAME NOT RUNNING: the dev instance (pid %d) has exited." % dev_pid()
    try:
        lines = open(os.path.join(DEV, "game.log"), encoding="utf-8", errors="replace").read().splitlines()
    except OSError:
        return msg
    for i, l in enumerate(lines):
        if "CRASH" in l:
            return msg + " It crashed:\n  " + "\n  ".join(x[:160] for x in lines[i:i + 3])
    return msg + " No crash in its log; last line:\n  " + (lines[-1][:160] if lines else "(empty log)")


def die_if_stopped():
    if not running():
        print(why_dead())
        sys.exit(3)


def send(cmds, timeout=120.0):
    tag = "%08x" % random.getrandbits(32)
    die_if_stopped()
    deadline = time.time() + 10
    while os.path.exists(CMD):  # previous batch not picked up yet
        if time.time() > deadline:
            die_if_stopped()
            sys.exit("game is running but not reading commands (a long frame, or stuck)")
        time.sleep(0.05)
    pos = out_size()
    tmp = CMD + ".tmp"
    with open(tmp, "w") as f:
        f.write(cmds.replace(";", "\n") + "\nsync " + tag + "\n")
    os.replace(tmp, CMD)
    deadline = time.time() + timeout
    checked = time.time()
    while time.time() < deadline:
        text = read_from(pos)
        if "done " + tag in text:
            lines = [l for l in text.splitlines() if l != "done " + tag]
            print("\n".join(lines))
            return
        if time.time() - checked > 1.0:  # did the game die while running these commands?
            checked = time.time()
            if not running():
                print(read_from(pos))
                print(why_dead())
                sys.exit(3)
        time.sleep(0.1)
    print(read_from(pos))
    sys.exit("timed out")


def start(args):
    data, level, extra, fresh = None, None, [], False
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--data":
            data = args[i + 1]; i += 2
        elif a == "--level":
            level = args[i + 1]; i += 2
        elif a == "--fresh":
            fresh = True; i += 1
        elif a == "--":
            extra = args[i + 1:]; break
        else:
            extra.append(a); i += 1
    data = data or os.path.join(ROOT, "freshdata" if "DS_DEV" not in os.environ else os.environ["DS_DEV"] + "_data")
    if fresh and os.path.isdir(data):
        shutil.rmtree(data)
    os.makedirs(DEV, exist_ok=True)
    if os.path.exists(OUT):
        os.remove(OUT)
    cmd = [os.environ.get("DS_EXE") or os.path.join(ROOT, "build", "deadspace.exe"), "--assets", os.path.join(ROOT, "dist/gamedata/assets"),
           "--lib", os.path.join(ROOT, "dist/gamedata/libDeadSpace.so"), "--data", data, "--dev", DEV,
           "--log", os.path.join(DEV, "game.log")] + (["--level", level] if level else []) + extra
    flags = 0x00000008 | 0x00000200 if os.name == "nt" else 0  # DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP
    proc = subprocess.Popen(cmd, cwd=ROOT, creationflags=flags, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
    with open(PIDFILE, "w") as f:  # "dev.py stop" only ever stops this instance
        f.write(str(proc.pid))
    deadline = time.time() + 60
    while time.time() < deadline:
        if os.path.exists(OUT) and "ready" in read_from(0):
            print("started")
            return
        time.sleep(0.2)
    sys.exit("game did not start")


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    op = sys.argv[1]
    if op == "start":
        start(sys.argv[2:])
    elif op == "send":
        timeout = 120.0
        if "--timeout" in sys.argv:
            timeout = float(sys.argv[sys.argv.index("--timeout") + 1])
        send(sys.argv[2], timeout)
    elif op == "status":  # exit code 3 when the game is not running
        if running():
            print("running (pid %d)" % dev_pid())
        else:
            print(why_dead())
            sys.exit(3)
    elif op == "stop":
        if os.path.exists(CMD):  # a batch nothing will read any more
            os.remove(CMD)
        if os.path.exists(OUT) and running():
            with open(CMD, "w") as f:
                f.write("quit\n")
        # then make sure the dev instance (by PID; never any other copy of the game) has exited
        if os.path.exists(PIDFILE):
            pid = int(open(PIDFILE).read().strip() or 0)
            deadline = time.time() + 5
            while pid and time.time() < deadline and pid_alive(pid):
                time.sleep(0.2)
            if pid and pid_alive(pid):
                subprocess.run(["taskkill", "/F", "/PID", str(pid)], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
            os.remove(PIDFILE)
        print("stopped")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
