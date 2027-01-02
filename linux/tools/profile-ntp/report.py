#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate and summarize a complete disposable-guest SNTP run."""
import sys
from pathlib import Path
from statistics import median


def report(rows, check_only=False):
    groups = {(old, sync): [] for old in (0, 1) for sync in (0, 1)}
    if rows[:1] != ["NTP_START"] or rows[-2:] != ["NET_exit 0", "NET_DONE"]:
        raise ValueError("incomplete NTP test")
    for line in rows[1:-2]:
        tag, *cols = line.split()
        old, sync, trial, status, replies, wall, cpu, peak, left, error = map(int, cols)
        samples = groups[old, sync]
        if (tag != "NTP" or trial != len(samples)-1 or status or
                min(replies, wall, cpu, peak) <= 0 or abs(error) > 50000 or
                (trial >= 0 and left)):
            raise ValueError(line)
        samples.append((wall, cpu, peak, abs(error), replies))
    for (old, sync), samples in sorted(groups.items(), reverse=True):
        if len(samples) != 21:
            raise ValueError("expected warmup and 20 trials")
        wall, cpu, peak, error, replies = zip(*samples[1:])
        if not check_only:
            print("BusyBox" if old else "native", "resync" if sync else "initial",
                  "wall_us", median(wall), sorted(wall)[18], max(wall),
                  "cpu_us", median(cpu), "peak_KiB", max(peak)//1024,
                  "abs_error_us", median(error), max(error), "replies", sum(replies))


if __name__ == "__main__":
    report(Path(sys.argv[1]).read_text().splitlines())
