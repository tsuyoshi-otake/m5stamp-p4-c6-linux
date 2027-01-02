#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Independently check every transition in the sanitized pool exercise."""
import re
import sys
from pathlib import Path


def require(test, why):
    if not test:
        raise ValueError(why)


def verify(text):
    lines = text.splitlines()
    require(len(lines) == 84 and lines[-1] == "POOL_PROBE_END", "incomplete run")
    require(re.fullmatch(r"IMAGE(?: [a-f0-9]{64}){3}", lines[0]), "missing image hashes")
    keys = ("total", "used", "largest_free", "alloc_fail", "system_alloc_fail",
            "fallback", "user_denied", "reserve_contig", "reserve_total")
    steps = (4095, 491520, 4097, -491520, 12289, -4095, -12289, -4097)
    delta = 0
    values = []
    for n, line in enumerate(lines[1:-1]):
        prefix, action, index, *fields = line.split()
        require(prefix == "pool" and int(index) == min(n, 80), "missing step")
        require(len(fields) == len(keys), "wrong number of counters")
        row = {}
        for key, token in zip(keys, fields):
            label, value = token.split("=")
            require(label == key and value.isdecimal(), "invalid counter")
            row[key] = int(value)
        if n == 0:
            base = row
            require(action == "start", "missing start")
        elif n == 81:
            require(action == "complete" and row == base, "incomplete cleanup")
        else:
            size = steps[(n-1) % 8]
            require(action == ("map" if size > 0 else "unmap"), "wrong operation")
            delta += ((abs(size) + 4095) // 4096 * 4096) * (1 if size > 0 else -1)
        require(row["used"] == base["used"] + delta, "unexpected allocation size")
        require(row["total"] == base["total"] == 10 * 1024 * 1024, "unexpected pool")
        require(not any(row[k] for k in keys[3:7]), "failure, denial or fallback")
        require(row["reserve_total"] == base["reserve_total"] and
                row["reserve_contig"] == base["reserve_contig"], "reserve change")
        require(max(row["reserve_contig"], 1200 * 1024) + 128 * 1024 <= row["largest_free"]
                <= row["total"] - row["used"], "contiguous floor or accounting violation")
        require(row["total"] - row["used"] >= max(row["reserve_total"], 2097152) + 131072,
                "total reserve violated")
        if n % 8 == 0:
            require(row == base, "fragmentation persisted at end of round")
        values.append(row)
    print("used baseline", base["used"], "peak", max(r["used"] for r in values))
    print("largest_free baseline", base["largest_free"], "minimum",
          min(r["largest_free"] for r in values))
    print("PASS 40 mappings, 40 releases, 10 complete rounds")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).read_text(encoding="ascii"))
