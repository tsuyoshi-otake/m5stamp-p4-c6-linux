#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Conservative cache key for repeat lab builds from a fixed source lock."""
import hashlib
import os
from pathlib import Path
import stat
import sys

def key(paths):
    h = hashlib.sha256()
    def field(data):
        h.update(len(data).to_bytes(8, "big"))
        h.update(data)
    def add(p):
        field(os.fsencode(p))
        mode = p.lstat().st_mode
        field(str(mode).encode())
        if stat.S_ISLNK(mode):
            field(os.fsencode(os.readlink(p)))
            add(p.resolve(strict=True))
        elif stat.S_ISDIR(mode):
            for child in sorted(p.iterdir()):
                add(child)
        elif stat.S_ISREG(mode):
            field(p.read_bytes())
        else:
            raise ValueError(f"unsupported input: {p}")
    for name in ("P4_WPA_COMPACT", "P4_SPLIT_SSH", "LAB_TOOLS", "BR2_GLOBAL_PATCH_DIR",
                 "SOURCE_DATE_EPOCH", "CC", "CFLAGS", "LDFLAGS", "MAKEFLAGS", "BR2_EXTERNAL"):
        field(name.encode())
        field(os.fsencode(os.environ.get(name, "")))
    for path in paths:
        add(Path(path))
    return h.hexdigest()

if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit("expected build inputs")
    print(key(sys.argv[1:]))
