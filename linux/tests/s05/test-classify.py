#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the native S05 classifier with isolated mock tools and a fake shim."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

MAIN = r"""
#include "boot.h"
#include <stdio.h>

int main(void)
{
	char result[64] = "";
	if (classify(result, sizeof(result))) puts("read-fail");
	else puts(result);
	return 0;
}
"""

VALID = bytearray(262144)
VALID[11:13] = b"\0\2"
VALID[510:512] = b"\x55\xaa"
ERASED = b"\xff" * len(VALID)


def install(tool, script):
    tool.write_text("#!/bin/sh\nset -eu\n" + script)
    tool.chmod(0o755)


def run(root, source):
    for name in ("proc", "sys/kernel/board", "tmp", "run", "bin", "usr/sbin"):
        (root / name).mkdir(parents=True)
    image = root / "tmp/boot.img"
    verdict = root / "sys/kernel/board/bootfat"
    cmdline = root / "proc/cmdline"
    trace = root / "trace"
    commit = root / "usr/sbin/boot-commit"
    install(commit, r"""
[ "$#" = 2 ] && [ "$1" = --check-fat ] && [ "$2" = "$IMAGE" ] || exit 10
echo check >> "$TRACE"
exit "$CHECK"
""")
    install(root / "bin/mount", r"""
[ "$#" = 6 ] && [ "$1" = -t ] && [ "$2" = vfat ] && [ "$3" = -o ] || exit 10
case ",$4," in *,ro,*) ;; *) exit 11 ;; esac
case ",$4," in *,loop,*) ;; *) exit 12 ;; esac
[ "$5" = "$IMAGE" ] && [ -d "$6" ] || exit 13
echo mount >> "$TRACE"
exit "$MOUNT"
""")
    install(root / "bin/umount", r"""
[ "$#" = 1 ] && [ -d "$1" ] || exit 10
echo umount >> "$TRACE"
exit "$UMOUNT"
""")
    main = root / "main.c"
    main.write_text(MAIN)
    binary = root / "classify"
    subprocess.run([os.environ.get("HOSTCC", "cc"), "-std=gnu11", "-D_GNU_SOURCE",
                    "-Wall", "-Wextra", "-Werror", "-Os", f'-DROOT="{root}"',
                    "-I", source, source / "classify.c", source / "io.c", main,
                    "-o", binary], check=True)

    def check(expect, content=VALID, shim="valid", args="", status=0, mount=0,
              umount=0, calls=""):
        trace.write_text("")
        if not image.is_symlink() and image.is_file():
            image.unlink()
        if content is not None:
            image.write_bytes(content)
        if shim is None:
            verdict.unlink(missing_ok=True)
        else:
            verdict.write_text(shim + "\n")
        cmdline.write_text(args + "\n")
        env = dict(PATH=str(root / "bin"), IMAGE=str(image), TRACE=str(trace),
                   CHECK=str(status), MOUNT=str(mount), UMOUNT=str(umount))
        for option in ("ASAN_OPTIONS", "UBSAN_OPTIONS"):
            if option in os.environ:
                env[option] = os.environ[option]
        result = subprocess.run([binary], cwd=root, env=env, check=False,
                                capture_output=True, text=True, timeout=5)
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == expect, (expect, result.stdout, result.stderr)
        assert trace.read_text().split() == calls.split(), (calls, trace.read_text())
        if not umount:
            assert not (root / "tmp/.classify_mnt").exists()

    checked = "check mount umount"
    check("ok", calls=checked)
    check("ok", shim=None, calls=checked)
    check("read-fail", shim="failed")
    check("read-fail", None)
    image.mkdir()
    check("read-fail", None)
    image.rmdir()
    (root / "control.img").write_bytes(VALID)
    image.symlink_to(root / "control.img")
    check("read-fail", None)
    image.unlink()
    check("read-fail", VALID[:-1])
    check("read-fail", VALID + b"\x00")
    for index in (11, 12, 510, 511):
        damaged = VALID.copy()
        damaged[index] ^= 1
        check("read-fail", damaged)
    for shim in (None, "unknown", "blank", "valid", "failed"):
        check("read-fail", ERASED, shim)
        check("read-fail", bytes(len(VALID)), shim)
    check("no-signature", ERASED, "erased")
    check("read-fail", VALID, "erased")
    check("read-fail", ERASED[:-1], "erased")
    check("read-fail", status=1, calls="check")
    check("fat-fail", status=2, calls="check")
    check("read-fail", status=3, calls="check")
    check("mount-fail", mount=1, calls="check mount")
    check("read-fail", args="es_bootfat=read-fail")
    check("mount-fail", args="console=ttyGS1 es_bootfat=mount-fail root=x")
    check("ok", args="es_bootfat=read-failure otheres_bootfat=mount-fail", calls=checked)
    check("ok", args="es_bootfat=no-signature", calls=checked)
    check("read-fail", ERASED, "blank", args="es_bootfat=ok")
    commit.rename(commit.with_suffix(".off"))
    check("read-fail")
    commit.with_suffix(".off").rename(commit)
    check("mount-fail", umount=1, calls=checked)
    # An unmount error must remain visible to the caller. Replacing the image
    # or mounting it read-write while the old loop is still attached is unsafe.
    assert (root / "tmp/.classify_mnt").is_dir()
    print("PASS: S05 native classifier, validation, forced-state and erasure gates")


with tempfile.TemporaryDirectory() as tmp:
    run(Path(tmp).resolve(), Path(sys.argv[1]).resolve())
