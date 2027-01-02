#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Repack a trusted M3-lab image in a temporary directory. No hardware access."""
from pathlib import Path
import argparse
import hashlib
import re
import shutil
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import p4linux as p4

START, END = 0x810000, 0xf10000
COMMAND = ("export PATH=/bin:/sbin:/usr/bin:/usr/sbin; /etc/init.d/S00mounts; "
           "mount -t tmpfs none /tmp; mount -t tmpfs none /run; "
           "/bin/sh /bootcase >/dev/ttyS0 2>&1; echo MB_DONE >/dev/ttyS0; exec /bin/sh")


def build(args, wd):
    raw = args.image.read_bytes()
    if len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs":
        raise ValueError("expected M3-lab 16 MiB flash layout")
    if p4.MODELS[args.board].encode() + b"\0" not in raw[0xf10000:0xf20000]:
        raise ValueError("board does not match DTB")
    root = wd / "root"
    sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
            args.image], check=True, stdout=sp.DEVNULL)

    def put(src, path):
        dst = root / path
        if not dst.resolve().is_relative_to(root) or dst.is_symlink():
            raise ValueError(path)
        shutil.copyfile(src, dst)
        dst.chmod(0o755)

    cmd = root / "usr/sbin/sysinfo"
    if cmd.is_symlink() or not cmd.read_bytes().startswith(b"#!/bin/sh"):
        raise ValueError("expected shell sysinfo")
    if args.mode == "plain":
        cmd.unlink()
    else:
        cmd.rename(root / "previous")
    cmd.symlink_to("../lib/board/sysinfo")
    put(args.binaries / "sysinfo","usr/lib/board/sysinfo")
    if args.mode == "bench":
        for name in ("zbb","bench","scan"):
            put(args.binaries / name,name)
        put(HERE / "check.sh","bootcase")
        put(HERE.parent / "profile-runtime.sh","profile")
    squash = wd / "root.sq"
    sp.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "2", "-no-progress", "-quiet",
            "-all-time","1700000000","-mkfs-time","1700000000"],
           stdout=sp.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    raw = raw[:START] + squash.read_bytes().ljust(END - START, b"\xff") + raw[END:]
    if args.mode in ("console", "plain"):
        return raw
    return p4.uart_image(raw, COMMAND)


def run(args, wd):
    raw = build(args, wd)
    print(hashlib.sha256(raw).hexdigest(), flush=True)
    if args.mode=="plain":
        (wd/"p4.bin").write_bytes(raw)
        sp.run([sys.executable, HERE.parents[2]/"tools/p4linux.py", args.board, "--mode","all",
                "--image",wd/"p4.bin","--cache",args.cache,"--logs",wd/"logs","--timeout","480"],check=True)
        return
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    (wd / "p4.bin").write_bytes(raw)
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "uart0",
                       "--timeout", "360s", "--exit-on", "MB_DONE"]
    required = {"MB_DONE", "SI root pass", "SI user pass", "SI scan pass",
                "PASS sysinfo", "SI exit done 0"}
    with sp.Popen(cmd,cwd=wd,stdin=sp.DEVNULL,stdout=sp.PIPE,stderr=sp.STDOUT) as proc:
        for line in proc.stdout:
            row=line.decode("ascii","replace").strip().removeprefix("UU")
            if re.fullmatch(r"(?:SI |PERF |POOL |PASS |MB_)[a-zA-Z0-9_ .-]+",row):
                print(row,flush=True)
                required.discard(row)
        if proc.wait() or required:
            raise SystemExit(f"incomplete run, missing {sorted(required)}")


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode",choices=("bench","plain"))
    parser.add_argument("board",choices=("stamp","tab5"))
    parser.add_argument("image", type=Path)
    parser.add_argument("binaries", type=Path)
    parser.add_argument("--cache", type=Path, default=Path("p4-cache"))
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
