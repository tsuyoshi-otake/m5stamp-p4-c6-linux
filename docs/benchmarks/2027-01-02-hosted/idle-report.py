#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the idle interval and process counters in filtered P4 + C6 traces."""
from decimal import Decimal
from pathlib import Path
import re
import sys


def require(condition, message):
    if not condition:
        raise ValueError(message)


def snapshot(lines, phase, probe, paired):
    processes, sched, pool, fields = {}, {}, {}, {}
    for row in lines:
        if not row.startswith(f"IDLE {phase} "):
            continue
        tag, *items = row.split()[2:]
        if tag in ("process", "sched"):
            pid, name, *values = items
            key = (pid, name)
            if tag == "process":
                require(len(values) == 1 and key not in processes, "process row")
                processes[key] = int(values[0])
            else:
                require(len(values) == 2 and key not in sched, "scheduler row")
                sched[key] = (Decimal(values[0]), int(values[1]))
        elif tag == "pool":
            key, number = items
            require(key not in pool, "duplicate pool value")
            pool[key] = int(number)
        else:
            require(tag not in fields, "duplicate counter")
            fields[tag] = items
    if paired:
        require(fields["wlan0"] == fields["udp67"] == ["present"], "interface or UDP port")
    else:
        require(fields["wlan0"] == ["absent"], "unexpected wireless device")
    require(all(pool[k] == 0 for k in ("alloc_fail", "fallback", "user_denied",
                                        "system_alloc_fail")), "allocation event")
    require(0 < pool["largest_free"] <= pool["total"] - pool["used"], "pool size")
    own = processes.pop((probe, "(probe)"))
    require(own > 0 and fields["probe_vsize"] == [str(own)], "probe size")
    require(len({pid for pid, _ in processes} | {probe}) == 1 + len(processes), "pid reuse")
    require(processes.keys() == sched.keys(), "scheduler coverage")
    names = [name for _, name in processes]
    require(names.count("(udhcpd)") == int(paired), "unexpected DHCP server count")
    for service in ("init", "bootsyncd", "inetd", "syslogd"):
        require(names.count(f"({service})") == 1, service)
    require(all(v > 0 for v in processes.values()), "empty process")
    used = sum(processes.values())
    require(pool["used"] - own == used and fields["used_without_probe"] ==
            fields["vsize_without_probe"] == [str(used)], "pool balance")
    return processes, sched, pool, fields


def parse(path):
    lines = path.read_text().splitlines()
    board, raw = re.fullmatch(r"INPUT (stamp|tab5) ([0-9a-f]{64})", lines[0]).groups()
    paired = lines[1].startswith("SHA256 ")
    if not paired:
        require(lines[-1] == "IDLE_SAMPLE_COMPLETE", "incomplete offline trace")
        return window(board, raw, lines[1:-1], False)
    for idx, name in enumerate(("p4.bin", "c6.bin", "p4-sdio.mjs"), 1):
        require(re.fullmatch("SHA256 " + re.escape(name) + " [0-9a-f]{64}", lines[idx]),
                "missing build digest")
    require(lines[4:7] == ["EVENT interface", "EVENT dhcp", "EVENT ap"] and
            lines[-1] == "EVENT done", "no confirmed AP and DHCP startup")
    return window(board, raw, lines[7:-1], True)


def window(board, raw, lines, paired):
    probe = re.fullmatch(r"IDLE start (\d+) warmup 65 seconds 50 wait fifo", lines[0])
    require(probe and all(r.startswith(("IDLE before ", "IDLE after "))
                          for r in lines[1:]), "idle boundaries")
    old, a, x, u = snapshot(lines, "before", probe[1], paired)
    new, b, y, v = snapshot(lines, "after", probe[1], paired)
    require(old == new and u["processes"] == v["processes"], "process churn")
    require(x["total"] == y["total"], "pool resize")
    start = Decimal(u["uptime"][0])
    wall = Decimal(v["uptime"][0]) - start
    if paired:
        require(180 <= start <= 182, "warmup")
    require(start >= 65 and abs(wall - 50) <= Decimal("0.10"), "idle interval")
    for key in ("cpu0", "cpu1", "cpu"):
        require(len(u[key]) == len(v[key]) >= 8, "tick columns")
        ticks = [int(t)-int(s) for s, t in zip(u[key], v[key])]
        expected = wall * (200 if key == "cpu" else 100)
        require(min(ticks) >= 0 and abs(sum(ticks[:8])-expected) < 10, key)
    runtime = {k: b[k][0]-a[k][0] for k in old}
    switches = [b[k][1]-a[k][1] for k in old]
    system = int(v["ctxt"][0])-int(u["ctxt"][0])
    require(min(runtime.values()) >= 0 and min(switches) >= 0 and system >= 0,
            "counter reset")
    sync = sum(t for (_, name), t in runtime.items() if name == "(bootsyncd)")
    return (board, len(old), sum(old.values()) // 1024, wall, sum(runtime.values()), sync,
            sum(switches), system, sum(ticks[:3]+ticks[5:8]), sum(ticks[:8]),
            y["largest_free"] // 1024, raw[:12])


if __name__ == "__main__":
    print("board tasks KiB sec task_ms sync_ms task_switches system_switches "
          "busy_ticks ticks largest_KiB input")
    for filename in sys.argv[1:]:
        print(*parse(Path(filename)))
