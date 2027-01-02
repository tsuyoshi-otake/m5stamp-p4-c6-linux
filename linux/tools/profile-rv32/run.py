#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Benchmark DHCP checksums and frames of trusted disposable M3-lab guests."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "profile-bootsync"))
from measure import START, END, p4


def build(a, wd):
    raw = a.image.read_bytes()
    root = wd / "root"
    sq = wd / "root.sq"
    sp.run(["unsquashfs", "-processors", "1", "-q", "-no-progress", "-o", str(START),
            "-d", root, a.image], check=True, stdout=sp.DEVNULL)
    for n in range(3):
        dest = root / f"bench{n}"
        shutil.copyfile(a.binaries / dest.name, dest)
        dest.chmod(0o755)
    with (root / "etc/inittab").open("a") as init:
        init.write("\n::once:/bin/sh /rvbench\n")
    (root / "rvbench").write_text("""exec >/dev/ttyGS1 2>/dev/null
echo
trap 'echo RV_DONE' EXIT
for n in 0 1 2 2 1 0 1 0 2 2 0 1 1 2 0 0 2 1; do
    "/bench$n" || { echo "RV $n error $?"; exit 1; }
done
echo RV_OK
""")
    sp.run(["mksquashfs", root, sq, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "1", "-no-progress", "-quiet",
            "-all-time", "1700000000", "-mkfs-time", "1700000000"], check=True, stdout=sp.DEVNULL)
    data = sq.read_bytes()
    if len(data) > END-START:
        raise ValueError("partition overflow")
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
                       "--timeout", "600s", "--exit-on", "RV_DONE"]
    ok = False
    import threading
    with sp.Popen(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as proc:
        guard = threading.Timer(630, proc.kill)
        guard.start()
        try:
            for line in proc.stdout:
                line = line.decode("ascii", "replace").strip()
                if p4.PANIC.search(line):
                    raise ValueError("guest panic")
                if re.fullmatch(r"RV [012] (?:empty|sums|frames|copies|logs|digest|error)(?: [0-9]+)+", line):
                    print(line, flush=True)
                if line == "RV_OK":
                    ok = True
            status = proc.wait()
        finally:
            guard.cancel()
            if proc.poll() is None:
                proc.kill()
    if status or not ok:
        raise ValueError("incomplete guest test")
    print("RV_PASS")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("image", type=Path)
    ap.add_argument("binaries", type=Path)
    ap.add_argument("--cache", type=Path, required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
