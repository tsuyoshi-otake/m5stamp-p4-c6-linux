#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the genuine local datagram path, isolated from the host daemon.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(mktemp -d /tmp/lab-syslogd.XXXXXXXX)
trap 'rm -rf "$root"' EXIT
mkdir "$root/dev" "$root/run" "$root/sbin"
src=$here/../buildroot-external/package/lab-services/src
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os \
	-DROOT="\"$root\"" "$src/syslogd.c" -o "$root/sbin/syslogd"

# Some sandboxed runners allow only unnamed IPC. In that case substitute
# a socketpair endpoint for the listener and still run all message/rotation
# checks. The executable used by normal CI has no test hooks.
python3 - "$root" "$src/syslogd.c" "${CC:-cc}" <<'PY'
import ctypes
import os
from pathlib import Path
import signal
import socket
import stat
import subprocess
import sys
import time

root = Path(sys.argv[1])
sock = root / "dev/log"
log = root / "run/messages"
rotated = root / "run/messages.0"
cmd = [str(root / "sbin/syslogd"), "-O", "/run/messages", "-s", "32", "-b", "1"]


def wait_for(pred):
    end = time.monotonic() + 5
    while not pred():
        if time.monotonic() >= end:
            raise AssertionError(pred)
        time.sleep(0.01)


def dispatch(data):
    if restricted:
        sender.send(data)
        return
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as c:
        c.settimeout(3)
        c.sendto(data, str(sock))


def logged(data):
    return log.exists() and data in log.read_bytes()


def run(args):
    return subprocess.run(args, timeout=5).returncode


assert run(cmd + ["-s", "0"]) == 2
assert run(cmd + ["-O", "/dev/null"]) == 2
assert run(cmd + ["-b", "2"]) == 2
try:
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM):
        restricted = False
except PermissionError:
    restricted = True
if restricted:
    sender, receiver = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    sender.settimeout(3)
    wrapper = root / "listener.c"
    wrapper.write_text(r'''
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#define socket(f,t,p) dup(0)
#define bind(fd,addr,size) ((void)(fd), (void)(addr), (void)(size), 0)
#define chmod(path,mode) 0
#include "syslogd.c"
''')
    subprocess.run([sys.argv[3], "-std=gnu11", "-D_GNU_SOURCE", "-Os", "-Wall",
                    "-Wextra", "-Werror", f'-DROOT="{root}"', "-I",
                    str(Path(sys.argv[2]).parent), str(wrapper), "-o", cmd[0]], check=True)
else:
    # Keep unrelated files intact and accept stale sockets.
    sock.write_bytes(b"keep")
    assert run(cmd) != 0 and sock.read_bytes() == b"keep"
    sock.unlink()
    other = root / "untouched"
    other.write_bytes(b"keep")
    log.symlink_to(other)
    assert run(cmd) != 0 and other.read_bytes() == b"keep" and not sock.exists()
    log.unlink()
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as stale:
        stale.bind(str(sock))

server = subprocess.Popen(cmd + ["-n"], stdin=receiver if restricted else None)
try:
    wait_for(lambda: logged(b"syslog.info syslogd started"))
    if not restricted:
        assert stat.S_IMODE(sock.stat().st_mode) == 0o666
        assert run(cmd + ["-n"]) != 0
    server.send_signal(signal.SIGHUP)
    dispatch(b"<37>Jan  2 15:04:05 su: + pts/0 m5:root\n\x00")
    dispatch(b"<30>init: starting pid 44\x00<28>udhcpd: lease\nissued\x1b")
    dispatch(b"untagged\x00\x00")
    dispatch(b"<99999999999999999999>bad")
    dispatch(b"<191>" + b"x" * 999)
    dispatch(b"\0\n")
    dispatch(b"<0>last")
    wait_for(lambda: logged(b"kern.emerg last\n"))
    text = log.read_bytes()
    assert b"Jan  2 15:04:05 " in text and b"auth.notice su: + pts/0 m5:root\n" in text
    assert b"daemon.info init: starting pid 44\n" in text
    assert b"daemon.warn udhcpd: lease issued^[\n" in text
    assert b"user.notice untagged\n" in text and b"user.notice <99999999999999999999>bad" in text
    assert b"local7.debug " + b"x" * 250 + b"\n" in text
    for n in range(210):
        dispatch(f"<13>rotation: SAMPLE{n} ".encode() + b"z" * 140)
    wait_for(lambda: logged(b"rotation: SAMPLE209 "))
    assert b"rotation: SAMPLE0 " in rotated.read_bytes()
    assert len(list(log.parent.glob("messages*"))) == 2
    for p in [log, rotated]:
        assert 0 < p.stat().st_size <= 32768 and stat.S_IMODE(p.stat().st_mode) == 0o600
finally:
    server.terminate()
    assert server.wait(timeout=3) == 0
assert not sock.exists() and logged(b"syslogd exiting")

if restricted:
    print("PASS: syslog receive loop and rotation on unnamed socketpair")
    sys.exit(0)

# Adopt only this test's child on Linux, then check vfork + exec readiness
# and clean up by PID, never by process name.
assert ctypes.CDLL(None).prctl(36, 1, 0, 0, 0) == 0  # PR_SET_CHILD_SUBREAPER
assert run(cmd) == 0
children = Path(f"/proc/self/task/{os.getpid()}/children").read_text().split()
assert len(children) == 1
pid = int(children[0])
try:
    dispatch(b"<37>detached-ready")
    wait_for(lambda: logged(b"auth.notice detached-ready"))
finally:
    os.kill(pid, signal.SIGTERM)
    wait_for(lambda: os.waitpid(pid, os.WNOHANG) == (pid, 0))
assert not sock.exists()
print("PASS: local syslog, rotation, restart, daemon readiness")
PY
