#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate bound hook samples and DHCP client/peer events separately."""
import sys
from pathlib import Path
from statistics import median


def report(rows, check_only=False):
    if rows[20:21] != ["DTEST hook OK"] or rows[-3:] != ["DTEST client_end", "NET_OK", "NET_DONE"]:
        raise ValueError("incomplete lease test")
    for i, version in enumerate(("old", "new")):
        wall, cpu, peak = [], [], []
        for number, line in enumerate(rows[i:20:2]):
            tag, name, mode, *cols = line.split()
            elapsed, runtime, high, count, left, status = map(int, cols)
            if tag != "LEASE" or name != version or left or status or min(elapsed, runtime) <= 0:
                raise ValueError(line)
            if number % 2:
                if mode != "mem" or min(count, high) < 0 or bool(count) != bool(high):
                    raise ValueError(line)
                if count:  # A short-lived process can exit before our first poll.
                    peak.append(high)
            else:
                if mode != "time" or count or high:
                    raise ValueError(line)
                wall.append(elapsed)
                cpu.append(runtime)
        if len(peak) < 3:
            raise ValueError("fewer than three memory observations")
        if not check_only:
            print(version, "wall_us", median(wall), "cpu_us", median(cpu),
                  "observed", len(peak), "peak_KiB", max(peak)//1024, "first_us", wall[0], cpu[0])
    events = rows[21:-3]
    peers = [int(line.split("=")[1]) for line in events if line.startswith("DPEER recv=")]
    if peers != [1, 3, 3, 7, 1, 3]:
        raise ValueError("unexpected DHCP message sequence")
    samples = [line.split() for line in events if line.startswith("DTEST ")]
    if (len(events) != len(peers) + len(samples) or
            [r[1] for r in samples] != ["bound", "cidle", "renew", "release"] or
            any(len(r) != 7 or r[2] != "(udhcpc)" or r[3:5] != samples[0][3:5] for r in samples)):
        raise ValueError("client PID or size changed")
    if not check_only:
        print("client_KiB", int(samples[0][4])//1024,
              "idle_ms", float(samples[1][5]) - float(samples[0][5]))


if __name__ == "__main__":
    report(Path(sys.argv[1]).read_text().splitlines())
