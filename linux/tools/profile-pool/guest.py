#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run one bounded mmap exercise on a private copy of the lab image."""
from pathlib import Path
import argparse
import hashlib
import re
import subprocess as sp
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "profile-bootsync"))
from measure import START, END, p4


def build(args, wd):
    raw = args.image.read_bytes()
    dtb = raw[END:END+65536]
    if (len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs" or
            p4.MODELS["stamp"].encode() + b"\0" not in dtb or b"init=/sbin/init" not in dtb):
        raise ValueError("expected a plain Stamp M3-lab image")
    root = wd / "root"
    sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
            args.image], check=True, stdout=sp.DEVNULL)
    table = root / "etc/inittab"
    if table.is_symlink() or not table.resolve().is_relative_to(root):
        raise ValueError("unsafe inittab")
    binary = args.probe.read_bytes()
    if not binary.startswith(b"bFLT"):
        raise ValueError("expected an RV32 bFLT probe")
    with (root / "pool-probe").open("xb") as out:
        out.write(binary)
    (root / "pool-probe").chmod(0o755)
    with table.open("a") as out:
        out.write("\n::once:/pool-probe --exercise\n")
    squash = wd / "root.sq"
    sp.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "2", "-no-progress", "-quiet",
            "-all-time", "1700000000", "-mkfs-time", "1700000000"],
           stdout=sp.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    joined = raw[:START] + squash.read_bytes().ljust(END - START, b"\xff") + raw[END:]
    print("IMAGE", *(hashlib.sha256(x).hexdigest() for x in (raw, binary, joined)), flush=True)
    return joined


def run(args, wd):
    (wd / "p4.bin").write_bytes(build(args, wd))
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "usb-jtag",
                       "--timeout", "240s", "--exit-on", "POOL_PROBE_END"]
    proc = sp.run(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT, timeout=260)
    text = proc.stdout.decode("ascii", "replace")
    rows = re.findall(r"pool (?:start|map|unmap|complete) \d+(?: [a-z_]+=\d+){9}", text)
    for row in rows:
        print(row)
    if (proc.returncode or p4.PANIC.search(text) or "POOL_PROBE_END" not in text or
            len(rows) != 82 or not rows[-1].startswith("pool complete 80 ")):
        raise ValueError("incomplete guest exercise")
    print("POOL_PROBE_END")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("image", type=Path)
    ap.add_argument("probe", type=Path)
    ap.add_argument("--cache", type=Path, default=Path("p4-cache"))
    options = ap.parse_args()
    options.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        run(options, Path(tmp))
