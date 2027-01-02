#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Inspect a matching release debug archive and its extracted, unmodified rootfs."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import os

GROUPS = {"bfq": r"^_*bfq_", "kyber": r"^_*kyber_", "deadline": r"^_*(?:dd_|deadline_)",
          "squash": r"^_*squashfs_", "fat": r"^_*(?:v?fat_|msdos_)", "overlay": r"^_*ovl_",
          "inotify": r"^_*inotify_", "sdio": r"^_*sdio_", "watchdog": r"^_*watchdog_"}


def groups(lines):
    ranges = {key: set() for key in GROUPS}
    for line in lines:
        parts = line.split()
        if len(parts) != 4 or parts[2] not in "tTrRdDbB":
            continue
        addr, length, _, name = parts
        for key, rx in GROUPS.items():
            if re.match(rx, name):
                start = int(addr, 16)
                ranges[key].add((start, start + int(length, 16)))
    for key, spans in ranges.items():
        end = total = 0
        for lo, hi in sorted(spans):
            total += max(0, hi - max(lo, end))
            end = max(end, hi)
        yield key, total


def printk_storage(symbols):
    """Count the static ring once even if the ELF contains aliases."""
    fields = ('__log_buf', '_printk_rb_static_descs', '_printk_rb_static_infos')
    table = {}
    for line in symbols:
        parts = line.split()
        if len(parts) == 4 and parts[2] in 'bBdD' and parts[3] in fields:
            table[parts[3]] = int(parts[1], 16)
    if len(table) == len(fields):
        return tuple(table[key] for key in fields)
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("debug", type=Path)
    ap.add_argument("root", type=Path)
    ap.add_argument("--cross", default=os.environ.get("CROSS_COMPILE", ""))
    a = ap.parse_args()
    elf = a.debug / "vmlinux"
    config = (a.debug / "kernel.config").read_bytes()
    print("config", hashlib.sha256(config).hexdigest())
    print("vmlinux", hashlib.sha256(elf.read_bytes()).hexdigest())
    for feature in ("SMP", "MMU", "INOTIFY_USER", "IOSCHED_BFQ", "MQ_IOSCHED_KYBER",
                    "MQ_IOSCHED_DEADLINE", "SQUASHFS_FILE_CACHE", "SQUASHFS_LZ4",
                    "SQUASHFS_ZLIB", "SQUASHFS_DECOMP_SINGLE", "USB_F_MASS_STORAGE"):
        name = "CONFIG_" + feature
        opt = next((line for line in config.decode().splitlines() if line.startswith(name + "=")),
                   name + "=n")
        print(opt)
    for sect in subprocess.check_output([a.cross + "size", "-A", elf], text=True).splitlines():
        fields = sect.split()
        if len(fields) == 3 and fields[0] in (".text", ".rodata", ".data", ".bss",
                                             ".init.text", ".init.data", ".data..percpu", ".rela.dyn"):
            print("section", *fields[:2])
    symbols = subprocess.check_output([a.cross + "nm", "-S", "--defined-only", elf], text=True)
    ring = printk_storage(symbols.splitlines())
    if ring:
        print("printk_bytes text descriptors metadata total", *ring, sum(ring))
    for key, size in groups(symbols.splitlines()):
        print("attributed", key, size)
    mods = sorted((a.root / "lib/modules").rglob("*.ko"))
    if not mods:
        raise SystemExit("no modules found")
    for mod in mods:
        print("module", mod.name, mod.stat().st_size)
    print("module_files", sum(p.stat().st_size for p in mods))


if __name__ == "__main__":
    main()
