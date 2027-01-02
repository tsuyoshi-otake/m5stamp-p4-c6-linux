#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare a disposable SSH supervision test image from the S05 lab guest."""
from pathlib import Path
import argparse
import hashlib
import shutil
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "profile-bootsync"))
from measure import START, END, p4


def build(args, wd):
    raw = args.image.read_bytes()
    if len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs":
        raise ValueError("expected M3-lab 16 MiB flash layout")
    dtb = raw[END:END+65536]
    if p4.MODELS[args.board].encode() + b"\0" not in dtb or b"init=/sbin/init" not in dtb:
        raise ValueError("board or init does not match DTB")
    root = wd / "root"
    sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
            args.image], check=True, stdout=sp.DEVNULL)

    def install(source, name):
        dst = root / name
        if not dst.resolve().is_relative_to(root) or dst.is_symlink():
            raise ValueError(name)
        shutil.copyfile(source, dst)
        dst.chmod(0o755)

    version = "old" if args.mode in ("old", "baseline") else "new"
    install(args.binaries / version, "usr/lib/board/init")
    if version == "new":
        for name in ("etc/init.d/S85ssh", "usr/sbin/watchdog-feed"):
            install(HERE.parents[1] / "m3-lab/rootfs-overlay" / name, name)
    if args.mode in ("test", "baseline"):
        install(HERE / "check.sh", "init-check")
        with (root / "etc/inittab").open("a") as init:
            init.write(f"\n::once:/bin/sh /init-check {args.mode}\n")
    if args.mode in ("test", "baseline", "plain"):
        install(args.bootsync, "usr/lib/board/bootsyncd")
        install(args.sysinfo, "usr/lib/board/sysinfo")
        cmd = root / "usr/sbin/sysinfo"
        if cmd.is_symlink() or not cmd.read_bytes().startswith(b"#!/bin/sh"):
            raise ValueError("expected shell sysinfo")
        cmd.unlink()
        cmd.symlink_to("../lib/board/sysinfo")
    squash = wd / "root.sq"
    sp.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "2", "-no-progress", "-quiet",
            "-all-time", "1700000000", "-mkfs-time", "1700000000"],
           stdout=sp.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    raw = raw[:START] + squash.read_bytes().ljust(END - START, b"\xff") + raw[END:]
    with args.output.open("xb") as dest:
        dest.write(raw)
    print(args.board, args.mode, hashlib.sha256(raw).hexdigest())


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("mode", choices=("old", "new", "test", "baseline", "plain"))
    ap.add_argument("board", choices=("stamp", "tab5"))
    ap.add_argument("image", type=Path)
    ap.add_argument("binaries", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("--bootsync", type=Path)
    ap.add_argument("--sysinfo", type=Path)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        build(args, Path(tmp))
