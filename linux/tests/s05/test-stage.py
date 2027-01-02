#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the native four-file S05 publication with private failure fixtures."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HARNESS = r"""
#include "boot.h"
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *fault;
static int reads, writes, renames, injected;
#define test(name) (!strcmp(fault, name))

ssize_t __real_read(int, void *, size_t);
ssize_t __real_write(int, const void *, size_t);
int __real_rename(const char *, const char *);
int __real_unlink(const char *);

ssize_t __wrap_read(int fd, void *data, size_t n)
{
    ++reads;
    if (test("partial") || test("eof")) {
        if (reads == 1) { errno = EINTR; return -1; }
        if (reads == 3) {
            ++injected;
            if (test("eof")) return 0;
        }
        if (n > 13) n = 13;
    }
    return __real_read(fd, data, n);
}

/* Fortified sanitizer builds can lower read() to __read_chk. */
ssize_t __wrap___read_chk(int fd, void *data, size_t n, size_t size)
{
    assert(n <= size);
    return __wrap_read(fd, data, n);
}

ssize_t __wrap_write(int fd, const void *data, size_t n)
{
    struct stat st;
    assert(!fstat(fd, &st) && (st.st_mode & 0777) == 0600);
    ++writes;
    if (test("partial") || test("enospc") || test("zero")) {
        if (writes == 1) { errno = EINTR; return -1; }
        if (writes == 3 && !test("partial")) {
            ++injected;
            if (test("zero")) return 0;
            errno = ENOSPC;
            return -1;
        }
        if (n > 5) n = 5;
    }
    if (test("stop-copy") && writes == 2) { ++injected; raise(SIGTERM); }
    return __real_write(fd, data, n);
}

int __wrap_rename(const char *src, const char *dst)
{
    ++renames;
    if (test("rename") && renames == 3) {
        ++injected;
        errno = EIO;
        return -1;
    }
    int rc = __real_rename(src, dst);
    if (test("stop-rename") && renames == 2 && rc == 0) { ++injected; raise(SIGTERM); }
    return rc;
}

int __wrap_unlink(const char *path)
{
    int rc = __real_unlink(path);
    if (test("stop-ble") && !strcmp(path, P("/tmp/ble-bonds.dat")) && !rc) {
        ++injected;
        raise(SIGTERM);
    }
    return rc;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    fault = argv[1];
    umask(0);
    assert(signal(SIGTERM, SIG_DFL) != SIG_ERR);
    int rc = stage_files();
    struct sigaction sa;
    assert(!sigaction(SIGTERM, NULL, &sa) && sa.sa_handler == SIG_DFL);
    assert(test("none") || injected == 1);
    if (test("eof") || test("enospc") || test("zero") || test("stop-copy"))
        assert(renames == 0);
    return rc ? 1 : 0;
}
"""

FILES = {
    "credentials.txt": b"# synthetic marker\r\n",
    "wpa_supplicant.conf": b"network={\n}\n",
    "config.txt": b"\xef\xbb\xbfhostname=demo\r\nchannel=6\r\nchannel=1",
    "ble-bonds.dat": bytes(range(256)) * 256,
}


def snapshot(directory):
    def entry(f):
        st = f.lstat()
        content = os.readlink(f) if f.is_symlink() else f.read_bytes()
        return st.st_ino, st.st_mode, st.st_nlink, content
    return {p.name: entry(p) for p in directory.iterdir()}


def main(base, src):
    root = base / "test root"
    boot, stage = root / "boot", root / "tmp"
    for directory in (boot, stage):
        directory.mkdir(parents=True)
    (base / "stage-test.c").write_text(HARNESS)
    exe = base / "test"
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE", "-std=gnu11",
                    "-Wall", "-Wextra", "-Werror", "-Os", f"-I{src}", f'-DROOT="{root}"',
                    "-Wl,--wrap=read,--wrap=__read_chk,--wrap=write,--wrap=rename,--wrap=unlink",
                    base / "stage-test.c", src / "io.c", src / "stage.c", "-o", exe],
                   check=True)

    def check(rc, fault="none"):
        original = snapshot(boot)
        before = snapshot(stage)
        p = subprocess.run([exe, fault], capture_output=True, timeout=5)
        assert p.returncode == rc, (fault, p.returncode, p.stderr)
        assert not p.stdout and not p.stderr
        assert snapshot(boot) == original
        if rc:
            # Verify the original inode and link count, including after a
            # failure following successful publication of earlier members.
            assert snapshot(stage) == before, fault
        else:
            assert set(f.name for f in stage.iterdir()) == set(original)
            for name in original:
                target = stage / name
                assert target.read_bytes() == (boot / name).read_bytes()
                assert target.stat().st_mode & 0o777 == 0o600

    for name, content in FILES.items():
        (boot / name).write_bytes(content)
    check(0, "partial")
    for name in FILES:
        (stage / name).write_bytes(b"old")
    for fault in ("eof", "enospc", "zero", "rename", "stop-copy", "stop-rename"):
        check(1, fault)
    (stage / "credentials.txt").unlink()
    check(1, "rename")  # The first replacement did not have a predecessor.
    (boot / "ble-bonds.dat").unlink()
    check(1, "stop-ble")
    check(0)
    assert not (stage / "ble-bonds.dat").exists()
    for name, content in FILES.items():
        path = boot / name
        path.write_bytes(b"x" * 65537)
        check(1)
        path.write_bytes(b"")
        check(0 if name == "config.txt" else 1)
        path.unlink()
        check(0 if name == "ble-bonds.dat" else 1)
        path.write_bytes(content)
    protected = root / "outside"
    protected.write_bytes(b"untouched")
    for directory in (boot, stage):
        path = directory / "config.txt"
        path.unlink()
        path.symlink_to(protected)
        check(1)
        assert protected.read_bytes() == b"untouched"
        path.unlink()
        path.write_bytes(FILES[path.name])
    check(0)
    print("PASS: S05 batch, 0600, sizes, BLE, symlinks, short I/O, rollback and SIGTERM")


with tempfile.TemporaryDirectory() as tmp:
    main(Path(tmp), Path(sys.argv[1]).resolve())
