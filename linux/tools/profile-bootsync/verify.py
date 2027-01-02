#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check event latency and the save protocol using only synthetic guest files."""
import argparse
from decimal import Decimal
from pathlib import Path
import re
import shutil
import subprocess as sp
import tempfile
from measure import END, HERE, START, p4


def run(args, wd):
    raw = args.image.read_bytes()
    if (len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs" or
            p4.MODELS[args.board].encode() + b"\0" not in raw[END:END+65536]):
        raise ValueError("board or flash layout mismatch")
    root = wd / "root"
    sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
            args.image], check=True, stdout=sp.DEVNULL)
    for name in ("check-old", "check-new", "check-zbb", "check.sh"):
        dst = root / name
        if dst.is_symlink() or dst.exists():
            raise ValueError(name)
        shutil.copyfile((HERE if name == "check.sh" else args.binaries)/name, dst)
        dst.chmod(0o755)
    squash = wd / "root.sq"
    sp.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "2", "-no-progress", "-quiet",
            "-all-time", "1700000000", "-mkfs-time", "1700000000"],
           stdout=sp.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    raw = raw[:START] + squash.read_bytes().ljust(END-START, b"\xff") + raw[END:]
    command = ("export PATH=/bin:/sbin:/usr/bin:/usr/sbin; /etc/init.d/S00mounts; "
               "mount -t tmpfs none /tmp; echo >/dev/ttyS0; "
               "/bin/sh /check.sh >/dev/ttyS0 2>&1; exec /bin/sh")
    (wd / "p4.bin").write_bytes(p4.uart_image(raw, command))
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "uart0",
                       "--timeout", "600s", "--exit-on", "BW_DONE"]
    proc = sp.run(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT, timeout=650)
    log = proc.stdout.decode("ascii", "replace").replace("\r", "")
    rows = [s for s in log.splitlines() if re.fullmatch("BW[ _][a-zA-Z0-9. _]+", s)]
    print(*rows, sep="\n")
    if proc.returncode or p4.PANIC.search(log) or rows[-2:] != ["BW_OK", "BW_DONE"]:
        raise ValueError("guest did not finish")
    for variant in ("old", "new", "zbb"):
        for key in ("link", "settle", "eject"):
            first, last = next(x.split()[-2:] for x in rows if x.startswith(f"BW {variant} {key} "))
            dt = Decimal(last) - Decimal(first)
            if not (0 <= dt <= 6) or (key == "settle" and dt < 3):
                raise ValueError("invalid timing")
            print(args.board, variant, key, dt, "s")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("board", choices=("stamp", "tab5"))
    ap.add_argument("image", type=Path)
    ap.add_argument("binaries", type=Path)
    ap.add_argument("--cache", type=Path, default=Path("p4-cache"))
    args = ap.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
