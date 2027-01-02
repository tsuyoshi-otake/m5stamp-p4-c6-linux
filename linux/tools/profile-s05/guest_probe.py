# SPDX-License-Identifier: GPL-2.0-only
"""Inject one test script into a private SquashFS copy for the emulator."""
import re
import subprocess as sp

from measure import START, END, p4

FAT, NEXT = 0xf40000, 0xf80000


def instrument(board, base, wd, check, *, panel=False):
    raw = base.read_bytes()
    if (len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs"
            or raw[NEXT:] != b"\xff" * (len(raw)-NEXT)):
        raise ValueError("expected an unconfigured M3-lab test image")
    dtb = raw[END:END+65536]
    if p4.MODELS[board].encode() + b"\0" not in dtb or b"init=/sbin/init" not in dtb:
        raise ValueError("wrong board or init")
    root = wd / "root"
    sp.run(["unsquashfs", "-no-progress", "-quiet", "-processors", "2",
            "-o", str(START), "-d", root, base], check=True, stdout=sp.DEVNULL)
    if (root / "etc/init.d/S05tmpfs").resolve() != root / "usr/lib/board/s05tmpfs":
        raise ValueError("expected native S05")
    init = root / "etc/inittab"
    if init.resolve() != init:
        raise ValueError("unexpected inittab")
    with (root / "probe").open("x") as f:
        f.write(check)
    if panel:
        content, count = re.subn(r"^tty1::(?:respawn|askfirst):.*$",
                                 "tty1::once:-/bin/sh /probe", init.read_text(),
                                 flags=re.MULTILINE)
        if board != "tab5" or count != 1:
            raise ValueError("expected one Tab5 panel console")
        init.write_text(content)
    else:
        with init.open("a") as f:
            f.write("\n::once:/bin/sh /probe\n")
    out = wd / "fs"
    sp.run(["mksquashfs", root, out, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "2", "-no-progress",
            "-quiet", "-all-time", "1700000000", "-mkfs-time", "1700000000"],
           check=True, stdout=sp.DEVNULL)
    if out.stat().st_size > END - START:
        raise ValueError("test rootfs too large")
    return raw[:START] + out.read_bytes().ljust(END - START, b"\xff") + raw[END:]
