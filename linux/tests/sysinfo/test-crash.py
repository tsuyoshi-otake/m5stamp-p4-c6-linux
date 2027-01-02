#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run sysinfo's UTC metadata listing against a private synthetic pstore."""
from datetime import datetime, timezone
import os
from pathlib import Path
import subprocess
import sys
import tempfile


WRAPPER = r"""
#include "info.h"
#include <assert.h>
#include <linux/fcntl.h>
#include <linux/stat.h>
#include <linux/time_types.h>
#include <stdlib.h>

static const char *mode;
long __real_call6(long, long, long, long, long, long, long);
long __wrap_call6(long nr, long a, long b, long c, long d, long e, long f)
{
    if (nr == __NR_clock_gettime) {
        assert(!a);
        if (eq(mode, "clock")) return -ENOSYS;
        ((struct __kernel_timespec *)b)->tv_sec = 1798761600; /* 2027-01-01 */
        return 0;
    }
    assert(nr == __NR_statx && (c & AT_SYMLINK_NOFOLLOW));
    if (eq(mode, "denied")) return -EACCES;
    long rc = __real_call6(nr, a, b, c, d, e, f);
    if (!rc) {
        struct statx *st = (struct statx *)e;
        st->stx_uid = st->stx_gid = 0;
        if (eq(mode, "ids")) {
            st->stx_uid = 23456;
            st->stx_gid = 89898;
            st->stx_size = 1234567890123456789ULL;
        }
    }
    return rc;
}

/* pstore records are not status text. Even when unreadable, only the
 * directory may be opened, and only inode metadata may be inspected. */
int __wrap_open_read(const char *path) { (void)path; abort(); }

int main(int argc, char **argv)
{
    assert(argc == 2);
    mode = argv[1];
    crashes();
    flush();
    return 0;
}
"""

ABSENT = "no pstore record (or not root / not a pstore image)\n"
TRUNCATED = "pstore listing truncated\n"


def main(base, src):
    (base / "wrapper.c").write_text(WRAPPER)
    exe = base / "test"
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE", '-DROOT="."',
                    "-std=gnu11", "-Os", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                    f"-I{src}", src / "io.c", src / "crash.c", base / "wrapper.c",
                    "-Wl,--wrap=call6,--wrap=open_read",
                    "-o", exe], check=True)
    store = base / "sys/fs/pstore"

    def run(mode="ok"):
        result = subprocess.run([exe, mode], cwd=base, capture_output=True, timeout=5)
        assert not result.returncode and not result.stderr, result.stderr
        return result.stdout.decode()

    def record(name, date="2027-01-01 00:00", mode=0o600):
        p = store / name
        p.write_bytes(b"test")
        p.chmod(mode)
        seconds = datetime.fromisoformat(date).replace(tzinfo=timezone.utc).timestamp()
        os.utime(p, (seconds, seconds))
        return p

    assert run() == ABSENT
    store.mkdir(parents=True)
    assert run() == ABSENT
    record(".hidden")
    (store / "directory").mkdir()
    os.mkfifo(store / "pipe")
    (store / "link").symlink_to(".hidden")
    assert run() == ABSENT
    first = record("dmesg-ramoops-0")
    line = "-rw-------    1 root     root             4 Jan  1 00:00 dmesg-ramoops-0\n"
    assert run() == line
    assert run("clock") == line.replace("00:00", " 2027")
    assert run("denied") == ABSENT
    assert run("ids") == ("-rw-------    1 23456    89898    1234567890123456789 "
                          "Jan  1 00:00 dmesg-ramoops-0\n")
    record("console-ramoops-0", "2024-02-29 12:34", 0o640)
    record("dmesg-ramoops-2", "2027-01-01 00:16")
    record("dmesg-ramoops-10", "2027-01-01 00:10")
    record("ftrace-ramoops-0", "2026-07-02 00:00")
    record("pmsg-ramoops-0", "2026-07-03 13:09")
    assert run() == (
        "-rw-r-----    1 root     root             4 Feb 29  2024 console-ramoops-0\n"
        + line +
        "-rw-------    1 root     root             4 Jan  1 00:10 dmesg-ramoops-10\n"
        "-rw-------    1 root     root             4 Jan  1  2027 dmesg-ramoops-2\n"
        "-rw-------    1 root     root             4 Jul  2  2026 ftrace-ramoops-0\n"
        "-rw-------    1 root     root             4 Jul  3 13:09 pmsg-ramoops-0\n")
    assert first.read_bytes() == b"test"
    for p in store.iterdir():
        if p.is_symlink() or not p.is_dir():
            p.unlink()
        else:
            p.rmdir()

    # Exercise both limits independently, including an exactly full buffer.
    for count, width in [(128, 10), (32, 255)]:
        names = [str(i).zfill(width) for i in range(count)]
        for name in reversed(names):
            record(name)
        full = run()
        assert [line.split()[-1] for line in full.splitlines()] == names
        record("extra" * (width // 5))
        assert run().endswith(TRUNCATED)
        for p in store.iterdir():
            p.unlink()
    print("PASS: pstore metadata, UTC, sorting, permissions, missing records and bounds")


with tempfile.TemporaryDirectory() as tmp:
    main(Path(tmp), Path(sys.argv[1]).resolve())
