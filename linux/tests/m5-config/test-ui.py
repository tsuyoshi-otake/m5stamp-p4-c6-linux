#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise native m5-config input with a PTY and deterministic m5-key events."""
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import termios
import time

MENU = Path(sys.argv[1]).resolve()


def program(path, source):
    path.write_text("#!/bin/sh\nset -eu\n" + source)
    path.chmod(0o755)


def test_pty(env):
    master, slave = pty.openpty()
    original = termios.tcgetattr(slave)
    try:
        with subprocess.Popen([MENU, "menu"], stdin=slave, stdout=slave, stderr=slave,
                              start_new_session=True, env=env) as proc:
            try:
                os.write(master, b"2\n2\n")
                end = time.monotonic() + 5
                out = b""
                while b"new password" not in out:
                    assert select.select([master], [], [], max(0, end-time.monotonic()))[0], out
                    out += os.read(master, 4096)
                assert not (termios.tcgetattr(slave)[3] & termios.ECHO)
                os.write(master, b"dummy")
                proc.send_signal(signal.SIGTERM)
                assert proc.wait(5) == 130
                assert termios.tcgetattr(slave) == original
            finally:
                if proc.poll() is None:
                    proc.kill()
    finally:
        os.close(master)
        os.close(slave)


def run(root):
    env = dict(PATH="/bin:/usr/bin", M5CFG_SPIN="1", M5CFG_FORCE_TOUCH="1", TEST_DIR=str(root))
    if "ASAN_OPTIONS" in os.environ:
        env["ASAN_OPTIONS"] = os.environ["ASAN_OPTIONS"]
    for name in ("TMP", "RUN_DIR", "ETC_BOARD", "BOOT_MNT", "BLDIR", "VT_PARAMS"):
        env["M5CFG_" + name] = str(root)
    for name, file in dict(WRITER="writer", M5_KEY="key", TEXTCOLOR_LIB="colors",
                           FBCON_ROTATE="rotate", INPUT_SYS="input", STATUS_TXT="status",
                           RAILS="absent", BLE_KBD="absent").items():
        env["M5CFG_" + name] = str(root / file)
    (root / "colors").touch()
    (root / "rotate").write_text("0\n")
    (root / "panel").mkdir()
    backlight = root / "panel/brightness"
    backlight.write_text("128\n")
    (root / "panel/max_brightness").write_text("255\n")
    (root / "config.txt").write_text("text_color=amber\n")
    events = root / "events"
    writes = root / "writes"
    program(root / "writer", r'''
test "$1" = touch-set && test "$3" = - || exit 64
IFS= read -r value
printf '%s=%s\n' "$2" "$value" >> "$TEST_DIR/writes"
''')
    program(root / "key", r'''
cd "$TEST_DIR"
IFS= read -r ev <events || exit 1
sed '1d' events >rest
mv rest events
case "$ev" in
    FAIL) exit 127 ;;
    EMPTY) exit 0 ;;
    STOP) kill -TERM "$PPID"; exit 1 ;;
    ATTACH) echo 1 >input/input1/device/present; ev='K b' ;;
    DETACH) echo 0 >input/input1/device/present; ev='T 6 6' ;;
esac
printf '%s\n' "$ev"
''')

    def play(*keys, rc=0, stdin="", **extra):
        events.write_text("".join(s + "\n" for s in keys))
        proc = subprocess.run([MENU, "menu"], env={**env, **extra}, input=stdin, timeout=8,
                              text=True, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        assert proc.returncode == rc, (proc.returncode, proc.stderr)
        assert not events.read_text(), events.read_text()
        assert not proc.stderr, proc.stderr
        return proc.stdout

    rows = subprocess.check_output([MENU, "_kbdump"], text=True).split()
    assert set(" ") | {k for k in rows if len(k) == 1} == set(map(chr, range(32, 127)))
    out = play("FAIL", "EMPTY", "T 1 20", "T 4 10", "T 20 10", "T 4 50", "T 20 10", "T 20 10")
    assert out.count("busy (low memory)") == 2
    assert all(x in out for x in ("== Wi-Fi ==", "== System ==", "[ exit ]", "\033]R\033]P0000000"))
    out = play("T 20 67", "T 20 48", "T 20 10", M5CFG_TPP="2")
    assert out.count("[ more 1/") == 2 and "[ more 2/" in out
    out = play("K 2", "K 1", "T 6 6", "FAIL", "K b", "T 20 10", "K enter", "K 0", "K 0")
    assert "> a_" in out and "> ab_" in out and "[ABC]" in out
    out = play("K 2", "K 2", "K x", "K y", "K z", "STOP", rc=130)
    assert "xyz" not in out and "*** (3)" in out and "\033]R" in out
    out = play("K 4", "K 1", "T 4 50", "STOP", rc=130)
    assert "value: 55" in out and backlight.read_text() == "128\n"
    out = play("K 4", "K 1", "T 4 50", "K c", "K enter", "K 0", "K 0")
    assert "unchanged" in out and backlight.read_text() == "128\n"
    assert not writes.exists()

    # The last choice is on the second page. Restore the selected palette on exit.
    out = play("K 4", "K 2", "T 20 67", "T 4 10", "K enter", "K 0", "K 0")
    assert "9 lcd" in out and "\033]R\033]P04e422c" in out
    assert writes.read_text() == "text_color=lcd\n"

    dev = root / "input/input1"
    (dev / "capabilities").mkdir(parents=True)
    (dev / "device").mkdir()
    (dev / "capabilities/key").write_text("7 ff fffffffe\n")
    (dev / "name").write_text("tab5-keyboard\n")
    present = dev / "device/present"
    present.write_text("1\n")
    out = play("K 2", "K 1", "K x", "T 20 10", "K enter", "K 0", "K 0")
    assert "keyboard connected" in out and "[ABC]" not in out and "> x_" in out
    out = play("K 2", "K 1", "T 9 10", "T 6 6", "K b", "T 20 10", "K enter", "K 0", "K 0")
    assert out.count("keyboard connected") == 1 and "[ABC]" in out and "> ab_" in out
    present.write_text("0\n")
    out = play("K 2", "K 1", "T 6 6", "ATTACH", "DETACH", "T 6 6", "T 20 10",
               "K enter", "K 0", "K 0")
    assert out.count("[ABC]") == 2 and "keyboard connected" in out and "> aba_" in out

    # SSH must never probe the panel, even if the test override is set.
    out = play(stdin="2\n0\n0\n", SSH_TTY="/dev/pts/8")
    assert "\033]P" not in out and "== System ==" in out
    test_pty({**env, "SSH_CONNECTION": "test"})


with tempfile.TemporaryDirectory() as tmp:
    run(Path(tmp))
print("PASS: VT events, OSK, keyboard hotplug, palette, preview, SSH/PTY and signal cleanup")
