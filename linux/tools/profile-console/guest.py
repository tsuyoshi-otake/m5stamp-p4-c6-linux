#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Replace only PID 1 and its local login lines in a trusted SSH test image."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "profile-bootsync"))
from measure import START, END, p4


def build(args, wd):
    raw = args.image.read_bytes()
    dtb = raw[END:END+65536]
    if (len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs" or
            p4.MODELS[args.board].encode() + b"\0" not in dtb or b"init=/sbin/init" not in dtb):
        raise ValueError("unexpected M3-lab layout, board or init")
    root = wd / "root"
    subprocess.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
                    args.image], check=True, stdout=subprocess.DEVNULL)
    init = root / "usr/lib/board/init"
    table = root / "etc/inittab"
    for file in (init, table):
        if file.is_symlink() or not file.resolve().is_relative_to(root):
            raise ValueError("unexpected rootfs links")
    if init.read_bytes() != (args.binaries / "old").read_bytes():
        raise ValueError("base init must match the rebuilt previous version")
    shutil.copyfile(args.binaries / "new", init)
    init.chmod(0o755)
    text = table.read_text()
    for tty in (["ttyGS1"] if args.board == "stamp" else ["ttyGS1", "tty1"]):
        kind = "askfirst" if tty == "ttyGS1" else "respawn"
        old = f"{tty}::{kind}:-/usr/sbin/console-wait"
        if text.count(old) != 1:
            raise ValueError("expected an earlier console entry")
        text = text.replace(old, f"{tty}::askfirst:-/bin/sh")
    table.write_text(text)
    squash = wd / "root.sq"
    subprocess.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
                    "-noappend", "-all-root", "-processors", "2", "-no-progress", "-quiet",
                    "-all-time", "1700000000", "-mkfs-time", "1700000000"],
                   stdout=subprocess.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    raw = raw[:START] + squash.read_bytes().ljust(END - START, b"\xff") + raw[END:]
    with args.output.open("xb") as out:
        out.write(raw)
    print(args.board, hashlib.sha256(raw).hexdigest())


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("board", choices=("stamp", "tab5"))
    ap.add_argument("image", type=Path)
    ap.add_argument("binaries", type=Path)
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        build(args, Path(tmp))
