#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read the measured guest rows. Never copy general UART output to a report."""
from pathlib import Path
import re
import statistics
import sys

ROW = re.compile(r"MB (factory|comments|configured) ([012]) (one|seven|list|menu|write) "
                 r"pool=(\d+) end=(-?\d+) wall=([0-9,]+) cpu=([0-9,]+)")
TASKS = dict(one="get hostname", seven="get ×7 (batch)", list="list",
             menu="menu → Wi-Fi → exit", write="set hostname (FAT)")
SETS = dict(factory="初期設定", comments="コメント100行追加", configured="設定済み")


def stats(s):
    data = sorted(map(int, s.split(",")))
    if len(data) != 20 or not all(data):
        raise ValueError("expected 20 positive times")
    return statistics.median(data) / 1000, data[18] / 1000


def parse(source):
    lines = [line.removeprefix("UU") for line in source.splitlines()]
    result = {}
    for line in lines:
        match = ROW.fullmatch(line)
        if match:
            fixture, impl, op, peak, residual, elapsed, cpu = match.groups()
            key = (fixture, int(impl), op)
            if key in result or int(residual) or int(peak) % 1024 or not int(peak):
                raise ValueError(f"duplicate row or unexpected pool usage for {key}")
            result[key] = (int(peak)//1024, *stats(cpu), *stats(elapsed))
        elif line.startswith(("MB ", "MB_FAIL")):
            raise ValueError("invalid sample or failed test")
    required = {"MB_DONE", "MB_OK", "MB_EXIT 0", *("MB_MATCH " + name for name in SETS)}
    if not required.issubset(lines) or len(result) != 35:
        raise ValueError("missing comparison, sample or completion marker")
    return result


def tables(data):
    for name, title in SETS.items():
        print(f"### {title}\n")
        print("| 操作 | ピーク KiB | CPU p50 ms | CPU p95 ms | 経過 p50 ms | 経過 p95 ms | 速度比 |")
        print("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
        for op, label in TASKS.items():
            if op == "write" and name != "factory":
                continue
            old, new = (data[name, i, op] for i in (0, 1))
            times = " | ".join(f"{a:.3f} → {b:.3f}" for a, b in zip(old[1:], new[1:]))
            print(f"| {label} | {old[0]} → {new[0]} | {times} | {old[3]/new[3]:.1f}倍 |")
        print()
    print("### RV32IMAC → Zbs（経過 p50、µs）\n")
    print("| 入力 | get hostname | 7項目一括 | list |")
    print("| --- | ---: | ---: | ---: |")
    for name, title in SETS.items():
        cells = [" → ".join(f"{data[name, i, op][3]*1000:.1f}" for i in (1, 2))
                 for op in ("one", "seven", "list")]
        print(f"| {title} | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    tables(parse(Path(sys.argv[1]).read_text(errors="replace")))
