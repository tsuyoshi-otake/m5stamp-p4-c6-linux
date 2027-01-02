#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare read-only sysinfo LUN detection to usb-lun state in a fake sysfs."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


WRAPPER = r"""
#include "info.h"
#include <stdlib.h>

int __real_read_fd(int fd, void *p, size_t n);
int __wrap_read_fd(int fd, void *p, size_t n)
{
    /* Split a line across calls, optionally failing after its first byte. */
    static int called;
    if (getenv("FAIL_READ") && called++) return -EIO;
    if ((getenv("SHORT_READ") || getenv("FAIL_READ")) && n) n = 1;
    return __real_read_fd(fd, p, n);
}

int main(void)
{
    usb();
    flush();
    return 0;
}
"""


def create_lun(udc, controller="ctrl", name="lun0"):
    lun = udc / "device/udc" / controller / "gadget" / name
    lun.mkdir(parents=True)
    for attr in ("forced_eject", "ro", "file"):
        (lun / attr).touch()
    return lun


def snapshot(root):
    def item(path):
        s = path.lstat()
        data = os.readlink(path) if path.is_symlink() else (
            path.read_bytes() if path.is_file() else None)
        return s.st_ino, s.st_mtime_ns, s.st_mode, data
    return {p: item(p) for p in root.rglob("*")}


def main(base, src, helper):
    (base / "wrapper.c").write_text(WRAPPER)
    exe = base / "test"
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-D_GNU_SOURCE", '-DROOT="."',
                    "-std=gnu11", "-Os", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                    f"-I{src}", src / "io.c", src / "usb.c", base / "wrapper.c",
                    "-Wl,--wrap=read_fd", "-o", exe], check=True)
    root = base / "test root"
    root.mkdir()
    udc = root / "sys/class/udc"
    boot = "/tmp/boot.img"

    def check(expected, *, short=False, fail=False):
        before = snapshot(root)
        env = dict(os.environ, RUN_SYSTEM_CLASS_UDC_ROOT=str(udc), BOOT_IMG=boot)
        if fail:
            # The shell helper runs head to read the first line.
            (base / "head").write_text("#!/bin/sh\nexit 1\n")
            (base / "head").chmod(0o755)
            env["PATH"] = str(base)
        old = subprocess.run(["/bin/sh", helper, "state"], cwd=root, env=env,
                             capture_output=True, timeout=5)
        assert old.returncode in (0, 2), old.stderr
        reference = old.stdout if not old.returncode else b"unavailable\n"
        assert reference == (expected + "\n").encode(), (expected, old)
        # The installed native tool must never follow shell test overrides.
        env = dict(os.environ, RUN_SYSTEM_CLASS_UDC_ROOT="missing", BOOT_IMG="other")
        env.pop("SHORT_READ", None)
        env.pop("FAIL_READ", None)
        if short:
            env["SHORT_READ"] = "1"
        if fail:
            env["FAIL_READ"] = "1"
        new = subprocess.run([exe], cwd=root, env=env, capture_output=True, timeout=5)
        assert (new.returncode, new.stdout, new.stderr) == (0, reference, b""), new
        assert snapshot(root) == before, "changed a sysfs fixture"

    check("unavailable")
    udc.mkdir(parents=True)
    check("unavailable")
    # /sys/class entries are symlinks to actual device directories.
    real = root / "sys/devices/dwc2"
    (udc / "udc 0").symlink_to(real)
    lun = create_lun(real)
    backing = lun / "file"
    for data, state in [
        (b"", "device-owned"), (b"\nignored", "device-owned"),
        (b"/tmp/boot.img", "host-owned"), (b"/tmp/boot.img\nother", "host-owned"),
        (b"/tmp/boot.img\r\n", "unavailable"), (b"/tmp/boot.im", "unavailable"),
        (b"/tmp/boot.img" + b"x" * 4096, "unavailable"), (b"other", "unavailable"),
    ]:
        backing.write_bytes(data)
        check(state)
    backing.write_text(boot + "\n")
    check("host-owned", short=True)
    check("unavailable", fail=True)
    for attr in ("forced_eject", "ro", "file"):
        path = lun / attr
        path.rename(lun / "saved")
        check("unavailable")
        path.mkdir()
        check("unavailable")
        path.rmdir()
        (lun / "saved").rename(path)

    # Shell globs ignore hidden names and non-LUN attributes. Exercise
    # multiple getdents64 batches with both matches and irrelevant entries.
    create_lun(udc / ".hidden")
    create_lun(real, ".hidden")
    create_lun(real, name="other")
    for i in range(50):
        (lun.parent / str(i)).touch()
    check("host-owned")
    another = create_lun(real, name="lun-extra")
    check("unavailable")
    (another / "ro").unlink()
    check("host-owned")
    second = create_lun(real, controller="another controller")
    check("unavailable")
    (second / "file").unlink()
    create_lun(udc / "udc1")
    check("unavailable")

    shutil.rmtree(udc)
    longest = create_lun(udc / ("x" * 255), "y" * 255, "lun" + "z" * 252)
    (longest / "file").write_text(boot + "\n")
    check("host-owned")
    print("PASS: USB ownership, ambiguity, bounded names, short reads, errors and read-only state")


with tempfile.TemporaryDirectory() as tmp:
    main(Path(tmp), Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
