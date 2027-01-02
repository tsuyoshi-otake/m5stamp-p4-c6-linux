#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the full set of sanitized idle samples before reporting deltas."""
import argparse
from decimal import Decimal
from pathlib import Path
import re
from statistics import median


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def parse(text, board, count, *, allow_probe_growth=False):
    rows = text.splitlines()
    header = re.fullmatch(rf"IMAGE {board} ([a-f0-9]{{64}}) ([a-f0-9]{{64}})", rows.pop(0))
    require(header, "missing or invalid image digest")
    sources = []
    for source in (line for line in rows if line.startswith("SOURCES ")):
        m = re.fullmatch("SOURCES ([01]) ([01]) ([012])", source)
        require(m, "malformed source flags")
        sources.append("".join(m.groups()))
    rows = [row for row in rows if not row.startswith("SOURCES ")]
    m = re.fullmatch(r"IDLE start (\d+) warmup 65 seconds 50 wait fifo", rows.pop(0))
    require(m, "expected 65 s warmup and 50 s FIFO wait")
    probe = m.group(1)
    phases = {"before": {}, "after": {}}
    for row in rows:
        prefix, phase, key, *data = row.split()
        require(prefix == "IDLE" and phase in phases and data, "unknown idle record")
        if key in ("process", "sched", "pool"):
            key = key + "." + data.pop(0)
        dest = phases[phase]
        require(key not in dest, "duplicate record")
        dest[key] = data
    a, b = phases.values()
    require(a.keys() == b.keys(), "different processes, counters or sources")
    require(("waits" in a) == count, "expected a separate counter build")

    def scalar(table, key):
        v, = table[key]
        require(v.isdecimal(), f"non-numeric {key}")
        return int(v)

    def delta(key):
        change = scalar(b, key) - scalar(a, key)
        require(change >= 0, f"decreasing {key}")
        return change

    require(delta("processes") == 0, "process started during sample")
    seconds = Decimal(b["uptime"][0]) - Decimal(a["uptime"][0])
    require(Decimal("49.95") <= seconds <= Decimal("50.10"), "unexpected interval")
    for core in ("cpu", "cpu0", "cpu1"):
        require(len(b[core]) == len(a[core]) >= 8, "short CPU row")
        ticks = [int(y) - int(x) for x, y in zip(a[core][:8], b[core][:8])]
        expected = 10000 if core == "cpu" else 5000
        require(min(ticks) >= 0 and abs(sum(ticks)-expected) < 50, "invalid CPU ticks")
    total_cpu = Decimal(0)
    total_size = total_switches = 0
    daemons = []
    processes = {}
    for key in sorted(a):
        if not key.startswith("process."):
            continue
        pid = key.split(".")[1]
        require(pid.isdecimal(), "invalid PID")
        if pid == probe:
            # The measurement shell can grow while collecting the process
            # list. Check both mappings before excluding them independently.
            for state in (a, b):
                name, size = state[key]
                require(name == "(probe)" and int(size) > 0 and int(size) == scalar(state, "probe_vsize"),
                        "probe mismatch")
            growth = scalar(b, "probe_vsize") - scalar(a, "probe_vsize")
            require(growth == 0 or (allow_probe_growth and growth > 0), "probe memory changed")
            continue
        require(a[key] == b[key], "process name or memory changed")
        name, size = a[key]
        require(name != "(probe)" and int(size) > 0, "invalid process entry")
        total_size += int(size)
        sched = "sched." + pid
        first, last = a[sched], b[sched]
        require(len(first) == len(last) == 3 and first[0] == last[0] == name, "scheduler PID mismatch")
        cpu = Decimal(last[1]) - Decimal(first[1])
        switches = int(last[2]) - int(first[2])
        require(cpu >= 0 and switches >= 0, "decreasing scheduler counter")
        total_cpu += cpu
        total_switches += switches
        processes[pid] = (name, int(size), cpu, switches)
        if name == "(bootsyncd)":
            daemons.append((int(size), cpu, switches))
    require("process." + probe in a and "process.1" in a, "missing probe or init")
    require(len(daemons) == 1, "expected one supervisor")
    for state in (a, b):
        require(state["wlan0"] == ["absent"], "wlan0 changed")
        require(scalar(state, "used_without_probe") == total_size == scalar(state, "vsize_without_probe"),
                "pool and resident mappings disagree")
        require(scalar(state, "pool.used") == total_size + scalar(state, "probe_vsize"), "pool mismatch")
        for key in ("alloc_fail", "fallback", "system_alloc_fail", "user_denied"):
            require(scalar(state, "pool." + key) == 0, "allocation failure or fallback")
    size, cpu, switches = daemons[0]
    return dict(image=header[1], binary=header[2], sources=tuple(sources), processes=processes,
                seconds=seconds, pool=total_size, daemon=size, ms=cpu, total_ms=total_cpu,
                switches=switches, total_switches=total_switches, system_switches=delta("ctxt"),
                waits=delta("waits") if count else None,
                voluntary=delta("voluntary") if "voluntary" in a else None,
                wakeups=delta("wakeups") if "wakeups" in a else None)


def read(path, board, count, *, single=False, allow_probe_growth=False):
    chunks = path.read_text(encoding="ascii").split("IDLE_SAMPLE_COMPLETE\n")
    require(chunks.pop() == "" and len(chunks) == (1 if count or single else 3), "incomplete set")
    runs = [parse(chunk, board, count, allow_probe_growth=allow_probe_growth) for chunk in chunks]
    for field in ("image", "binary", "pool", "daemon", "sources"):
        require(len({r[field] for r in runs}) == 1, f"non-matching {field}")
    return runs


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    fingerprints = set()
    for name in ("old", "new"):
        path = args.directory / f"samples-{name}.txt"
        runs = read(path, args.board, False)
        counts, = read(path.with_name(f"samples-{name}-count.txt"), args.board, True)
        require(bool(runs[0]["sources"]) == (name == "new"), "missing or unexpected event monitor")
        for variant in (counts, runs[0]):
            require(variant["binary"] not in fingerprints, "reused executable")
            fingerprints.add(variant["binary"])
        require(counts["sources"] == runs[0]["sources"], "different notification sources")
        print(name, "sources", runs[0]["sources"], "monitor waits (separate boot)", counts["waits"])
        for field in ("pool", "daemon", "ms", "total_ms", "switches", "total_switches", "system_switches"):
            values = [r[field] for r in runs]
            print(name, field, "median", median(values), "range", min(values), max(values))
    zbb, = read(args.directory / "samples-zbb.txt", args.board, False, single=True)
    require(zbb["binary"] not in fingerprints, "Zbb executable matches a different variant")
    require(zbb["sources"] == runs[0]["sources"], "different Zbb notification sources")
    print("zbb", "single boot, not a median")
    for field in ("pool", "daemon", "ms", "total_ms", "switches", "total_switches", "system_switches"):
        print("zbb", field, zbb[field])
