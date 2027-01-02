#!/usr/bin/env python3
"""Exercise the console handoff on a PTY without starting a real login shell."""
import os
from pathlib import Path
import select
import subprocess
import tempfile
import termios
import time
import unittest

LINUX = Path(__file__).resolve().parents[1]
PACKAGE = LINUX / "buildroot-external/package/respawn"
# A native executable preserves argv[0], unlike a shebang interpreter.
STUB = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv) {
    const char *tag = getenv("CONSOLE_TEST");
    if (argc != 1 || strcmp(argv[0], "-/bin/sh") || !tag || strcmp(tag, "passed"))
        return 1;
    printf("login %ld\n", (long)getpid());
    fflush(stdout);
    const char expected[] = "xyz\n";
    for (size_t i = 0; i < sizeof(expected) - 1; ++i)
        if (getchar() != expected[i]) return 2;
    return 0;
}
"""


# Simulate a signal, then a stream that only accepts short writes.
SHORT_WRITE = r"""
#include <errno.h>
#include <unistd.h>
extern ssize_t __real_write(int, const void *, size_t);
ssize_t __wrap_write(int fd, const void *buf, size_t n) {
    static int interrupted;
    if (!interrupted) {
        interrupted = 1;
        errno = EINTR;
        return -1;
    }
    return __real_write(fd, buf, n > 3 ? 3 : n);
}
"""


class ConsoleWait(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        d = tempfile.TemporaryDirectory()
        cls.addClassCleanup(d.cleanup)
        stub = Path(d.name) / "login"
        cls.binary = Path(d.name) / "console-wait"
        flags = ["cc", "-std=gnu11", "-Os", "-Wall", "-Wextra", "-Werror"]
        subprocess.run(flags + ["-x", "c", "-", "-o", stub], input=STUB, text=True, check=True)
        subprocess.run(flags + [f'-DCONSOLE_SHELL="{stub}"', PACKAGE / "src/console-wait.c",
                                "-o", cls.binary], check=True)
        cls.interrupted = Path(d.name) / "interrupted"
        subprocess.run(flags + [f'-DCONSOLE_SHELL="{stub}"', PACKAGE / "src/console-wait.c",
                                "-Wl,--wrap=write", "-x", "c", "-", "-o", cls.interrupted],
                       input=SHORT_WRITE, text=True, check=True)
        cls.env = dict(os.environ, CONSOLE_TEST="passed")

    def wait_for(self, fd, marker):
        deadline = time.monotonic() + 5
        buf = b""
        while marker not in buf:
            timeout = max(0, deadline - time.monotonic())
            if not select.select([fd], [], [], timeout)[0]:
                self.fail(f"missing {marker!r} in {buf!r}")
            buf += os.read(fd, 1024)

    def exercise_tty(self, first, rest, binary=None):
        master, slave = os.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        # Non-default values make missing VMIN/VTIME restoration observable.
        settings = termios.tcgetattr(slave)
        settings[6][termios.VMIN] = 3
        settings[6][termios.VTIME] = 7
        termios.tcsetattr(slave, termios.TCSANOW, settings)
        original = termios.tcgetattr(slave)
        with subprocess.Popen([binary or self.binary], stdin=slave, stdout=slave, stderr=slave,
                              env=self.env) as p:
            try:
                self.wait_for(master, b"M5 console ready - type a command or press Enter")
                self.assertFalse(termios.tcgetattr(slave)[3] & (termios.ICANON | termios.ECHO))
                os.write(master, first)
                self.wait_for(master, f"login {p.pid}".encode())
                self.assertEqual(termios.tcgetattr(slave), original)
                if rest:
                    os.write(master, rest)
                self.assertEqual(p.wait(timeout=5), 0)
            finally:
                if p.poll() is None:
                    p.kill()

    def test_first_key_and_handoff(self):
        # No Enter before the shell starts. It must receive this first byte.
        self.exercise_tty(b"x", b"yz\n")

    def test_pasted_command(self):
        self.exercise_tty(b"xyz\r", b"")

    def test_interrupted_and_short_writes(self):
        self.exercise_tty(b"xyz\r", b"", self.interrupted)

    def test_no_tty(self):
        result = subprocess.run([self.binary], input=b"xyz\n", capture_output=True,
                                env=self.env, timeout=5, check=True)
        self.assertIn(b"login ", result.stdout)
        self.assertNotIn(b"M5 console ready", result.stdout + result.stderr)

    def test_native_init(self):
        # Use the actual init event loop with two real PTYs. The only
        # executable allowed in a vfork child is the private test stub.
        pkg = PACKAGE.parent
        with tempfile.TemporaryDirectory() as cwd:
            cmd = ["cc", "-std=gnu11", "-D_GNU_SOURCE", "-Os", "-Wall", "-Wextra", "-Werror",
                   "-I", pkg / "bootsyncd/src", "-I", pkg / "lab-services/src",
                   LINUX / "tests/test-init-console.c", "-o", "init-pty"]
            subprocess.run(cmd, cwd=cwd, check=True)
            subprocess.run(["./init-pty"], cwd=cwd, check=True, timeout=30)

    def test_lab_overlays_and_build(self):
        for suffix in ("", "-tab5"):
            tab = LINUX / f"m3-lab/rootfs-overlay{suffix}/etc/inittab"
            consoles = [line for line in tab.read_text().splitlines() if line.startswith("tty")]
            expected = ["ttyGS1::askfirst:-/bin/sh"]
            if suffix:
                expected.append("tty1::askfirst:-/bin/sh")
            self.assertEqual(consoles, expected)
        for path in (PACKAGE / "respawn.mk", LINUX / "build-m1.sh", LINUX / "m3-lab/post-build.sh"):
            self.assertIn("usr/sbin/console-wait", path.read_text(), path)


if __name__ == "__main__":
    unittest.main()
