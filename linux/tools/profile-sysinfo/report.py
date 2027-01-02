#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate guest.py bench output and print the measurements. No UART input."""
import argparse
from decimal import Decimal
from pathlib import Path
import re
from statistics import median

NAMES = ("before", "native", "zbb")


def read(path):
    rows = iter(path.read_text(encoding="ascii").splitlines())

    def take(pattern):
        match = re.fullmatch(pattern, next(rows, ""))
        if not match:
            raise ValueError(f"missing or malformed record, expected {pattern}")
        return match.groups()

    take("[a-f0-9]{64}")
    for name in ("scan", "root", "user"):
        take(f"SI {name} pass")
    result = {}
    for index, name in enumerate(NAMES):
        series = []
        for run in range(3):
            wall, cpu = map(int, take(rf"SI time {index} {run} (\d+) (\d+)"))
            if not wall or not cpu:
                raise ValueError("empty batch")
            series.append((wall, cpu, 100 * cpu / wall))
        wall, cpu, load = map(median, zip(*series))
        base, peak, count = map(int, take(rf"SI pool {index} (\d+) (\d+) (\d+) 0 0 0 1"))
        if not base or not peak or not count or (index and (peak > 65536 or count != 1)):
            raise ValueError("invalid pool or unexpected exec")
        result[name] = dict(wall=wall, cpu=cpu, load=load, peak=peak,
                            helpers=count - 1, shell=[])
    for _ in range(3):
        for name in NAMES:
            a, b, ticks = take(rf"PERF {name} 10 (\d+\.\d+) (\d+\.\d+) (\d+)")
            ms = (Decimal(b) - Decimal(a)) * 1000
            if ms <= 0:
                raise ValueError("invalid guest clock")
            result[name]["shell"].append((ms, int(ticks)))
    for name in NAMES:
        base, high, delta, samples = map(int, take(rf"POOL {name} (\d+) (\d+) (\d+) (\d+)"))
        if not base or not samples or not delta or high - base != delta:
            raise ValueError("invalid shell memory sample")
        if name != "before" and delta > 65536:
            raise ValueError("shell peak exceeds target")
        result[name]["extra"] = delta
    for pattern in ("PASS sysinfo", "SI exit done 0", "MB_DONE"):
        take(pattern)
    if next(rows, None) is not None:
        raise ValueError("unexpected trailing data")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("samples", type=Path)
    data = read(parser.parse_args().samples)
    ref = data["before"]
    print("mode wall_ms cpu_ms one_core_pct extra_KiB helper_exec speedup cpu_saved_pct "
          "memory_saved_pct shell_ms shell_cpu_ticks shell_extra_KiB")
    for name, row in data.items():
        ms, ticks = map(median, zip(*row["shell"]))
        print(f"{name} {row['wall']/1000:.3f} {row['cpu']/1000:.3f} {row['load']:.1f} "
              f"{row['peak']/1024:g} {row['helpers']} {ref['wall']/row['wall']:.2f} "
              f"{100*(1-row['cpu']/ref['cpu']):.1f} {100*(1-row['peak']/ref['peak']):.1f} "
              f"{ms:g} {ticks} {row['extra']/1024:g}")
