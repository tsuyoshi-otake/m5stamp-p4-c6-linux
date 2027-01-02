#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check normal boots for both versions, including absence of waiting helpers."""
from collections import Counter
from decimal import Decimal
from pathlib import Path
from statistics import median
import argparse
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "profile-bootsync"))
from report import read, require


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    ticks = {"old": [], "new": []}
    for i, row in enumerate((args.directory / "handoff-ns.txt").read_text().splitlines()):
        name, ns = row.split()
        require(name == ("old", "new", "new", "old")[i % 4], "not paired")
        require(ns.isdecimal() and int(ns) > 0, "invalid latency")
        ticks[name].append(Decimal(ns) / 1000)
    for name, values in ticks.items():
        require(len(values) == 100, "expected 100 handoffs")
        print(name, "host_us median", median(values), "range", min(values), max(values))
    series = []
    common = identity = None
    for name in ("old", "new"):
        path = args.directory / f"samples-{name}.txt"
        runs = read(path, args.board, False, allow_probe_growth=True)
        expect = (1 if args.board == "stamp" else 2) if name == "old" else 0
        rows = []
        for run in runs:
            processes = run["processes"]
            helpers = [v for v in processes.values() if v[0] == "(console-wait)"]
            require(len(helpers) == expect, "unexpected helper count")
            require(processes["1"][0] == "(init)", "missing PID 1")
            require(sum(v[0] == "(init)" for v in processes.values()) == 1, "duplicate init")
            others = Counter((label, size) for label, size, _, _ in processes.values()
                             if label not in ("(init)", "(console-wait)"))
            current = (run["binary"], run["sources"], others)
            if common is None:
                common = current
            require(common == current, "different monitor, sources or other services")
            _, init, cpu, switches = processes["1"]
            rows.append(dict(helpers=expect, init_KiB=init / 1024, pool_KiB=run["pool"] / 1024,
                             init_ms=cpu, init_switches=switches, monitor_ms=run["ms"],
                             total_ms=run["total_ms"], total_switches=run["total_switches"],
                             system_switches=run["system_switches"]))
        require(identity != runs[0]["image"], "identical inputs")
        identity = runs[0]["image"]
        for key in rows[0]:
            values = [r[key] for r in rows]
            print(name, key, "median", median(values), "range", min(values), max(values))
        series.append(runs[0]["pool"])
    print("saved_KiB", Decimal(series[0]-series[1]) / 1024)


if __name__ == "__main__":
    main()
