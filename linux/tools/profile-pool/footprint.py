#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare bFLT page footprints with the three idle pool snapshots for each build."""
import argparse
from hashlib import sha256
from pathlib import Path
import struct
from subprocess import check_output
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "profile-bootsync"))
from report import read, require

BASE = {"old": "573641c4e8d5c80f45f206307a01dd56bcef872bdb0216b23b5dabd2f27ce7e6",
        "new": "83f7de10b6e3bdecacd1911d855a66c29f7cdba0fca06b6b9ab6573e6f36b827"}


def compare(name, image, samples):
    require(sha256(image.read_bytes()).hexdigest() == BASE[name], "different console test input")
    runs = read(samples / f"samples-{name}.txt", "stamp", False, allow_probe_growth=True)
    catalog = {}
    for run in runs:
        for key, size, _, _ in run["processes"].values():
            catalog.setdefault(key.strip("()"), []).append(size)
    for service, sizes in sorted(catalog.items()):
        require(len(sizes) == 3 and min(sizes) == max(sizes), "service or size changed")
        folder = "usr/sbin" if service in ("mdnsd", "console-wait") else "usr/lib/board"
        data = check_output(["unsquashfs", "-cat", "-o", str(0x810000), image, f"{folder}/{service}"])
        magic, version, _, _, _, bss_end, stack, _, _, flags = struct.unpack_from(">4s9I", data)
        require((magic, version, flags) == (b"bFLT", 4, 3), "expected RAM | GOTPIC")
        if service == "bootsyncd":
            require(sha256(data).hexdigest() == runs[0]["binary"], "monitor changed")
        static = ((bss_end + stack + 4095) // 4096) * 4096
        print(name, service, bss_end, stack, static, sizes[0], sizes[0] - static)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("old", type=Path)
    ap.add_argument("new", type=Path)
    ap.add_argument("samples", type=Path)
    args = ap.parse_args()
    print("version name bss_end stack rounded vsize excess")
    for version in BASE:
        compare(version, getattr(args, version), args.samples)
