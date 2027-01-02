#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the real Linux event loop in an isolated, disposable Tab5 tree."""
import errno
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time


SRC = Path(__file__).resolve().parents[1] / "buildroot-external/package/bootsyncd/src"


def has_link_notifications():
    # Some test containers deny AF_NETLINK even for passive listeners. In
    # that case require the loop to report fallback but still test inotify.
    try:
        with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as sock:
            sock.bind((0, 1))  # RTMGRP_LINK, no requests or host changes
    except OSError as error:
        if error.errno not in (errno.EACCES, errno.EPERM, errno.EAFNOSUPPORT, errno.EPROTONOSUPPORT):
            raise
        return False
    return True


def fixture(work):
    board = work / "board"
    for folder in ("run", "tmp", "usr/sbin", "etc/init.d", "sys/class/udc"):
        (board / folder).mkdir(parents=True)
    dt = board / "sys/firmware/devicetree/base"
    for prop, value in (("model", "M5Stack Tab5"), ("soc/usb@50000000/dr_mode", "host"),
                        ("soc/usb@50040000/status", "disabled")):
        path = dt / prop
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(value.encode() + b"\0")
    image = board / "tmp/boot.img"
    image.write_text("old")
    (board / "run/.bootsync-seen").touch()
    # Capture only synthetic arguments and a child PID, outside the watches.
    script = board / "etc/init.d/S40network"
    script.write_text('#!/bin/sh\nprintf "%s %s\\n" "$$" "$*" >> network\nsleep 0.05\nexit 23\n')
    script.chmod(0o700)
    (board / "usr/sbin/bootsyncd").write_text('printf "%s\\n" "$*" >> saves\n')
    return board


def exercise(work, board, daemon):
    log = work / "log"
    network = work / "network"
    saves = work / "saves"
    run = board / "run"
    pending = run / ".bootsync-pending"

    def check(ok, message):
        if not ok:
            raise AssertionError(f"{message}\n{log.read_text()}")

    def wait_for(condition, seconds, message):
        deadline = time.monotonic() + seconds
        while not condition():
            check(daemon.poll() is None and time.monotonic() < deadline, message)
            time.sleep(0.01)

    def publish(name, value):
        staged = work / "staged"
        staged.write_text(value + "\n")
        staged.replace(run / name)

    wait_for(lambda: "ownership=no-drive" in log.read_text(), 3, "startup")
    link = int(has_link_notifications())
    check(f"events files=1 link={link} usb=2" in log.read_text(), "subscriptions")
    check((run / ".bootsync-ready").exists() and not pending.exists(), "startup state")

    def ask(command, count):
        start = time.monotonic()
        publish(".es-netreq", command)
        wait_for(lambda: network.exists() and network.read_text().count("\n") >= count,
                 0.95, "request not dispatched promptly")
        delay = time.monotonic() - start
        pid, args = network.read_text().splitlines()[count - 1].split(" ", 1)
        check(args == command and delay < 1, "wrong or delayed network command")
        # Exit while the parent is in ppoll. No watched file changes until
        # the waitpid status appears, so a directory event cannot rescue it.
        wait_for(lambda: f"S40network pid {pid} exited with status 23" in log.read_text(),
                 0.95, "child not reaped promptly")
        return delay

    dispatch = ask("apply wifi_link", 1)
    publish(".boot-request", "1")
    wait_for(pending.exists, 0.95, "generation rename missed")
    publish(".boot-request", "2")
    time.sleep(0.4)
    # An inode replacement with the same mtime must restart the quiet time.
    image = board / "tmp/boot.img"
    staged = work / "replacement"
    staged.write_text("new")
    stamp = image.stat().st_mtime_ns
    os.utime(staged, ns=(stamp, stamp))
    start = time.monotonic()
    staged.replace(image)
    wait_for(lambda: saves.exists() and not pending.exists(), 4.5, "save timeout")
    quiet = time.monotonic() - start
    check(quiet >= 2.98, "saved before three seconds of quiet")
    publish(".boot-request", "2")  # duplicate hint for an already saved generation
    dispatch = max(dispatch, ask("stop", 2))
    check(not pending.exists() and saves.read_text().splitlines() == ["--save settle 0:2"],
          "early, duplicate or missing save")
    check(len(network.read_text().splitlines()) == 2, "duplicate network command")
    daemon.send_signal(signal.SIGTERM)
    check(daemon.wait(timeout=1) == 0, "shutdown")
    print(f"PASS: bootsyncd live inotify, rtnetlink={link}, dispatch={dispatch:.3f}s, "
          f"quiet={quiet:.3f}s, child exit and shutdown")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        board = fixture(work)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-D_GNU_SOURCE",
                        '-DROOT="board"', "-Wall", "-Wextra", "-Werror", "-Os",
                        SRC / "bootsyncd.c", SRC / "network.c", "-o", "daemon"],
                       cwd=work, check=True)
        with (work / "log").open("wb") as log:
            daemon = subprocess.Popen(["./daemon"], cwd=work, stdin=subprocess.DEVNULL,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                exercise(work, board, daemon)
            finally:
                if daemon.poll() is None:
                    daemon.kill()
                daemon.wait()


if __name__ == "__main__":
    main()
