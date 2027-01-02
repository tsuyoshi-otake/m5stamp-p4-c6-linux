#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate paired RV32 runs and print CPU and elapsed microseconds per batch."""
from pathlib import Path
import statistics
import sys

def report(path):
    rows = Path(path).read_text().splitlines()
    order = [0, 1, 2, 2, 1, 0, 1, 0, 2, 2, 0, 1, 1, 2, 0, 0, 2, 1]
    names = ["empty", "sums", "frames", "copies", "logs"]
    times = {n: [] for n in range(3)}
    for variant in order:
        group = []
        for name in names:
            fields = rows.pop(0).split()
            if len(fields) != 5 or fields[:3] != ["RV", str(variant), name]:
                raise ValueError("wrong sample order")
            group.append(tuple(map(int, fields[3:])))
        if rows.pop(0) != f"RV {variant} digest 136821278":
            raise ValueError("incorrect result")
        times[variant].append(group)
    if rows != ["RV_PASS"]:
        raise ValueError("incomplete run")
    print("mode", *names)
    for n, groups in times.items():
        print(n, *["/".join(str(statistics.median(x)) for x in zip(*pairs))
                   for pairs in zip(*groups)])

if __name__ == "__main__":
    report(sys.argv[1])
