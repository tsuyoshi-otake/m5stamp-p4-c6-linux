#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Boot and check the disposable test image. Never return raw serial logs."""
import argparse
from decimal import Decimal
from pathlib import Path
import re
import subprocess as sp
import tempfile
from image import build, p4


def run(args, wd):
    args.mode = "baseline" if args.baseline else "test"
    args.output = wd / "p4.bin"
    build(args, wd)
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "usb-jtag",
                       "--timeout", "720s", "--exit-on", "SSH_TEST_DONE"]
    proc = sp.run(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT, timeout=780)
    log = proc.stdout.decode("ascii", "replace").replace("\r", "")
    rows = re.findall(r"SSH_TEST(?:_DONE| [a-zA-Z0-9_ .]+)", log)
    print(*rows, sep="\n")
    if (proc.returncode or p4.PANIC.search(log) or not rows or rows[-1] != "SSH_TEST_DONE"
            or any("FAIL" in row for row in rows)):
        raise ValueError("guest failed")
    phases = ("parent", "baseline") if args.baseline else ("parent", "stop", "keygen_fail", "concurrent", "keys")
    for phase in phases:
        if "SSH_TEST " + phase + " pass" not in rows:
            raise ValueError("missing " + phase)
    trials = [row.split()[2:] for row in rows if row.startswith("SSH_TEST retry ")]
    if len(trials) != 2 or any(not Decimal("1.99") <= Decimal(b)-Decimal(a) < 3 for a, b in trials):
        raise ValueError("listener restart delay")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("board", choices=("stamp", "tab5"))
    ap.add_argument("image", type=Path)
    ap.add_argument("binaries", type=Path)
    ap.add_argument("bootsync", type=Path)
    ap.add_argument("sysinfo", type=Path)
    ap.add_argument("--baseline", action="store_true", help="measure recovery with the earlier respawn")
    ap.add_argument("--cache", type=Path, default=Path("p4-cache"))
    args = ap.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
