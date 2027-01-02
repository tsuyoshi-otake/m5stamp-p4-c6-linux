#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check a complete fixed-input matrix and summarize both pressure levels."""
from decimal import Decimal
from math import ceil
from pathlib import Path
import re
from statistics import median
import sys

PROFILES = ("lz4-32", "lz4-16", "lz4-64", "gzip-32")
MODES = ("idle", "load")
SETTINGS = {"stamp": "1024 128", "tab5": "640 0"}


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def elapsed(begin, end):
    delta = (Decimal(end) - Decimal(begin)) * 1000
    require(delta >= 0, "clock moved backwards")
    return int(delta)


def parse_phase(block):
    records = [line.split() for line in block.splitlines()]
    require(records[0][:2] == ["FS", "begin"] and records[-1][:2] == ["FS", "finished"]
            and records[-2] == ["PASS", "120"], "incomplete phase")
    samples = [s for s in records if s[0] == "round"]
    reads = [s for s in records if s[0] == "flash"]
    for group in samples, reads:
        require([int(s[1]) for s in group] == list(range(1, 121)), "missing/duplicate round")
    counters = {}
    for s in records:
        if len(s) == 2 and s[0] != "PASS":
            counters.setdefault(s[0], []).append(int(s[1]))
    for name in ("alloc_fail", "user_denied", "oom_kill", "pgscan_direct",
                 "allocstall_normal", "allocstall_movable"):
        require(len(counters[name]) >= 4 and len(set(counters[name])) == 1,
                "pressure event: " + name)
    return dict(ms=[elapsed(s[2], s[3]) for s in samples],
                sectors=sum(int(s[2]) for s in reads),
                busy=int(records[-1][-1])-int(records[0][-1]),
                available=min(counters["MemAvailable:"]),
                largest=min(counters["largest_free"]) // 1024)


def parse(path):
    lines = path.read_text().splitlines()
    require(lines[-1] == "FS_PASS", f"{path}: guest failed")
    token, board, profile, size, room, manifest, sqhash, image = lines[0].split()
    require(token == "ROOT" and int(size)+int(room) == 7*1024**2, "layout mismatch")
    require(all(re.fullmatch("[0-9a-f]{64}", s) for s in (manifest, sqhash, image)),
            "invalid digest")
    require(lines[1:4] == ["FS enter", "FS copied", "FS settings "+SETTINGS[board]],
            "unexpected guest settings")
    commands = []
    for index, name in ((4, "config"), (7, "sysinfo")):
        start, first, warm = [s.split() for s in lines[index:index+3]]
        require([r[1] for r in (start, first, warm)] == [name, "first", "warm"],
                "incomplete command timing")
        commands += [elapsed(start[2], first[2]), elapsed(first[2], warm[2])/10]
    idle, load = "\n".join(lines[10:-1]).removeprefix("FS mode idle\n").split("\nFS mode load\n")
    require(lines[10] == "FS mode idle", "missing idle")
    return ((board, manifest, image), (profile, int(size), int(room), sqhash),
            commands, {"idle": parse_phase(idle), "load": parse_phase(load)})


def report(folder):
    common = set()
    print("format KiB free_KiB config_first/warm_ms sysinfo_first/warm_ms")
    rows = []
    for profile in PROFILES:
        group = [parse(folder / f"{profile}-{run}.txt") for run in range(1, 4)]
        common.update(g[0] for g in group)
        require(len(common) == 1, "input, board or manifest changed")
        require(len({g[1] for g in group}) == 1 and group[0][1][0] == profile,
                "rootfs changed between repeats")
        _, size, free, _ = group[0][1]
        print(profile, size//1024, free//1024, *map(median, zip(*(g[2] for g in group))))
        for mode in MODES:
            runs = [g[3][mode] for g in group]
            times = sorted(t for run in runs for t in run["ms"])
            rows.append([profile, mode, len(times), median(times),
                         times[ceil(.95*len(times))-1], max(times),
                         sum(r["busy"] for r in runs), sum(r["sectors"] for r in runs),
                         min(r["available"] for r in runs), min(r["largest"] for r in runs)])
    print("format mode rounds p50_ms p95_ms max_ms busy_ticks sectors available_KiB largest_KiB")
    for row in rows:
        print(*row)
    print("PASS", sum(row[2] for row in rows))


if __name__ == "__main__":
    report(Path(sys.argv[1]))
