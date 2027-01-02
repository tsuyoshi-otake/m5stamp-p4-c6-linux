#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate three cold boots per SSH supervisor and compare idle residency."""
import argparse
from collections import Counter
from decimal import Decimal
from pathlib import Path
from statistics import median
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "profile-bootsync"))
from report import read, require


def inspect(run, old):
    processes = run["processes"]
    require(processes["1"][0] == "(init)", "PID 1 must be init")
    metrics = dict(pool_KiB=Decimal(run["pool"]) / 1024, resident_processes=len(processes),
                   total_ms=run["total_ms"], total_switches=run["total_switches"],
                   system_switches=run["system_switches"])
    for name in ("init", "inetd", "respawn"):
        rows = [row for row in processes.values() if row[0] == f"({name})"]
        expected = 0 if name == "respawn" and not old else 1
        require(len(rows) == expected, f"expected {expected} {name} processes")
        _, size, cpu, switches = rows[0] if rows else (None, 0, Decimal(0), 0)
        metrics[name + "_KiB"] = Decimal(size) / 1024
        metrics[name + "_ms"] = cpu
        metrics[name + "_switches"] = switches
    # PIDs can differ across boots. Preserve multiplicity, especially tty
    # waiters on Tab5. Only init and the removed respawn may differ in size.
    others = Counter((name, size) for name, size, _, _ in processes.values()
                     if name not in ("(init)", "(respawn)"))
    return metrics, others


def compare(before, after):
    require(before[0]["image"] != after[0]["image"], "identical flash images")
    require(before[0]["binary"] == after[0]["binary"], "different bootsyncd binaries")
    require(before[0]["sources"] and before[0]["sources"] == after[0]["sources"],
            "missing or inconsistent bootsyncd event sources")
    results = {"old": [], "new": []}
    reference = None
    for version, runs in (("old", before), ("new", after)):
        for run in runs:
            row, others = inspect(run, version == "old")
            if reference is None:
                reference = others
            require(others == reference, "other process count or memory changed")
            results[version].append(row)
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    # The probe's heap can grow during enumeration. The shared validator
    # subtracts its actual size at each endpoint, checking the resident sum.
    before, after = (read(args.directory / f"samples-{name}.txt", args.board, False,
                          allow_probe_growth=True) for name in ("old", "new"))
    results = compare(before, after)
    print("version metric median min max")
    for version, rows in results.items():
        for key in rows[0]:
            values = [r[key] for r in rows]
            print(version, key, median(values), min(values), max(values))
    print("pool_saved_KiB", results["old"][0]["pool_KiB"] - results["new"][0]["pool_KiB"])


if __name__ == "__main__":
    main()
