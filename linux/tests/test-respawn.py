#!/usr/bin/env python3
"""Exercise the NOMMU supervisor's process lifecycle with isolated host children."""
from contextlib import contextmanager
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "buildroot-external/package/respawn/src/respawn.c"
CHILD = """\
import os, signal, sys, time

def event(value):
    with open("events", "a") as f:
        print(value, file=f)

assert os.environ["MARK"] == "kept"
assert sys.argv[1:] == ["two words", "", "--", "-p", "-d"]
signal.signal(signal.SIGTERM, lambda *_: event("TERM"))
signal.signal(signal.SIGCONT, lambda *_: event("CONT"))
event(os.getpid())
# Model wpa_supplicant still talking to the driver during shutdown.
while not os.path.exists("release"):
    time.sleep(.01)
event("done")
"""


@unittest.skipUnless(sys.platform == "linux", "Linux process and signal API required")
class Respawn(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.binary = Path(tmp.name) / "respawn"
        subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        SOURCE, "-o", cls.binary], check=True, timeout=30)

    @contextmanager
    def supervisor(self, *args):
        with tempfile.TemporaryDirectory() as tmp:
            self.dir = Path(tmp)
            self.pidfile = self.dir / "child.pid"
            self.events = self.dir / "events"
            self.events.touch()
            (self.dir / "child.py").write_text(CHILD)
            # Executable text without a shebang exercises execvp's shell fallback.
            runner = self.dir / "run me"
            runner.write_text('exec "$PYTHON" child.py "$@"\n')
            runner.chmod(0o755)
            env = dict(os.environ, PATH=f"/missing:{tmp}", PYTHON=sys.executable, MARK="kept")
            cmd = [self.binary, *args, "two words", "", "--", "-p", "-d"]
            p = subprocess.Popen(cmd, cwd=tmp, env=env, start_new_session=True)
            try:
                yield p
            finally:
                try:
                    os.killpg(p.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                p.wait(timeout=3)

    def until(self, condition):
        deadline = time.monotonic() + 5
        while not condition():
            if time.monotonic() >= deadline:
                self.fail(f"timed out, child events: {self.events.read_text()!r}")
            time.sleep(.01)

    def running(self, n):
        self.until(lambda: len(self.events.read_text().splitlines()) >= n)
        pid = self.events.read_text().splitlines()[n - 1]
        self.until(lambda: self.pidfile.exists() and self.pidfile.read_text() == pid + "\n")
        return int(pid)

    def test_restart_and_pidfile(self):
        with self.supervisor("-d1", "-pchild.pid", "--", "run me") as p:
            first = self.running(1)
            self.assertNotEqual(first, p.pid)
            start = time.monotonic()
            os.kill(first, signal.SIGKILL)
            self.until(lambda: not self.pidfile.exists())
            self.assertNotEqual(first, self.running(2))
            self.assertGreaterEqual(time.monotonic() - start, .9)
            p.terminate()
            self.until(lambda: "TERM" in self.events.read_text())
            (self.dir / "release").touch()
            self.assertEqual(p.wait(timeout=3), 0)
            self.assertFalse(self.pidfile.exists())

    def test_stop_waits_and_forwards_only_one_term(self):
        for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
            args = ["-d0", "./run me"] if sig == signal.SIGHUP else ["--", "./run me"]
            with self.subTest(sig=sig), self.supervisor(*args) as p:
                self.until(lambda: self.events.stat().st_size)
                p.send_signal(sig)
                self.until(lambda: "TERM" in self.events.read_text())
                p.terminate()
                time.sleep(.1)
                self.assertIsNone(p.poll())
                (self.dir / "release").touch()
                self.assertEqual(p.wait(timeout=3), 0)
                self.assertEqual(self.events.read_text().splitlines()[1:], ["TERM", "done"])

    def test_stop_continue_and_interruptible_backoff(self):
        with self.supervisor("-d", "30", "-p", "child.pid", "--", "./run me") as p:
            pid = self.running(1)
            # Stop and continue also raise SIGCHLD, but the same child is alive.
            os.kill(pid, signal.SIGSTOP)
            status = Path(f"/proc/{pid}/status")
            self.until(lambda: "State:\tT" in status.read_text())
            os.kill(pid, signal.SIGCONT)
            self.until(lambda: "CONT" in self.events.read_text())
            self.assertEqual(self.pidfile.read_text(), f"{pid}\n")
            os.kill(pid, signal.SIGKILL)
            self.until(lambda: not self.pidfile.exists())
            p.terminate()
            self.assertEqual(p.wait(timeout=3), 0)
            self.assertEqual(self.events.read_text().splitlines(), [str(pid), "CONT"])

    def test_usage(self):
        invalid = [[], ["--"], ["-x"], ["-p"], ["-d"], ["-p", "file", "--"]]
        for value in ("", "-1", "garbage", "1s", "4294967296"):
            invalid.append(["-d", value, "--", "/bin/sleep", "1"])
        for args in invalid:
            with self.subTest(args=args):
                result = subprocess.run([self.binary, *args], capture_output=True, timeout=3)
                self.assertEqual(result.returncode, 2)
                self.assertIn(b"usage:", result.stderr)


if __name__ == "__main__":
    unittest.main()
