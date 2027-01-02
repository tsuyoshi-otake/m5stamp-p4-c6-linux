#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Benchmark identical root trees of trusted disposable M3-lab guests."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "profile-bootsync"))
from measure import START, END, p4


def digest(data):
    return hashlib.sha256(data).hexdigest()


def tree(root):
    h = hashlib.sha256()
    for f in sorted(root.rglob("*")):
        st = f.lstat()
        h.update(f"{f.relative_to(root)} {st.st_mode:o} ".encode())
        if f.is_symlink():
            h.update(str(f.readlink()).encode())
        elif f.is_file():
            h.update(digest(f.read_bytes()).encode())
        elif not f.is_dir():
            raise ValueError(f"unsupported file {f}")
        h.update(b"\0")
    return h.hexdigest()


def build(a, wd):
    raw = a.image.read_bytes()
    if (len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs" or
            p4.MODELS[a.board].encode() + b"\0" not in raw[END:END+65536]):
        raise ValueError("wrong flash layout")
    root, check = wd / "root", wd / "verify"
    sq = wd / "root.sq"

    def unpack(src, dst, offset=0):
        sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(offset), "-d", dst,
                src], check=True, stdout=sp.DEVNULL)

    unpack(a.image, root, START)
    for src in (HERE / "guest.sh", HERE.parent / "check-pipeline.sh", HERE.parent / "profile-pipeline.sh"):
        with (root / src.name).open("xb") as out:
            out.write(src.read_bytes())
        (root / src.name).chmod(0o644)
    with (root / "etc/inittab").open("a") as init:
        init.write("\n::once:/bin/sh /guest.sh\n")
    comp, size = a.profile.split("-")
    options = ["-Xhc"] if comp == "lz4" else ["-Xcompression-level", "9"]
    sp.run(["mksquashfs", root, sq, "-comp", comp, *options, "-b", size+"k",
            "-noappend", "-all-root", "-processors", "1", "-no-progress", "-quiet",
            "-all-time", "1700000000", "-mkfs-time", "1700000000"], check=True, stdout=sp.DEVNULL)
    desc = sp.check_output(["unsquashfs", "-s", sq], text=True)
    if "Compression "+comp not in desc or "Block size "+str(int(size)*1024) not in desc:
        raise ValueError("bad squashfs metadata")
    unpack(sq, check)
    fingerprint = tree(root)
    if fingerprint != tree(check):
        raise ValueError("changed manifest")
    data = sq.read_bytes()
    shutil.rmtree(root)
    shutil.rmtree(check)
    sq.unlink()
    if len(data) > END-START:
        raise ValueError("partition overflow")
    print("ROOT", a.board, a.profile, len(data), END-START-len(data), fingerprint, digest(data), digest(raw), flush=True)
    return raw[:START] + data.ljust(END-START, b"\xff") + raw[END:]


def run(a, wd):
    raw = build(a, wd)
    p4.unpack(p4.asset("emu", a.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", a.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    (wd / "p4.bin").write_bytes(raw)
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "usb-jtag",
                       "--timeout", "2400s", "--exit-on", "FS_DONE"]
    ok = False
    import threading
    with sp.Popen(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as proc:
        guard = threading.Timer(2450, proc.kill)
        guard.start()
        try:
            for line in proc.stdout:
                line = line.decode("ascii", "replace").strip()
                if p4.PANIC.search(line):
                    raise ValueError("guest panic")
                if re.fullmatch(r"(?:FS [a-z]+|FS mode (?:idle|load)|phase [a-z]+|flash|round|PASS|"
                                r"pgscan_direct|allocstall_\w+|oom_kill|pgscan_kswapd|MemAvailable:|Slab:|"
                                r"Cached:|largest_free|alloc_fail|user_denied|used)(?: [0-9.]+)*", line):
                    print(line, flush=True)
                if line == "FS_PASS":
                    ok = True
            status = proc.wait()
        finally:
            guard.cancel()
            if proc.poll() is None:
                proc.kill()
    if status or not ok:
        raise ValueError("incomplete guest test")
    print("FS_PASS")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("board", choices=("stamp", "tab5"))
    ap.add_argument("image", type=Path)
    ap.add_argument("profile", choices=("lz4-16", "lz4-32", "lz4-64", "gzip-32"))
    ap.add_argument("--cache", type=Path, required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
