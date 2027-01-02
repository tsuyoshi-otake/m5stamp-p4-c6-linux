#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the observation and transfer tools against fixtures only, without a radio."""
import csv
from io import StringIO
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools/profile-duplex"


def put(path, data):
    p = root / path
    p.parent.mkdir(exist_ok=True, parents=True)
    p.write_text(data)
    return p


def observe(*args):
    data = sp.check_output([root/"observe", "0", *args], text=True)
    for private in ("0104A8C0", "192.168.4.", "11:22", "PRIVATE"):
        assert private not in data
    return {k: int(v) for k, v in next(csv.DictReader(StringIO(data))).items()}


def transfer(*args, result=0, mode="full"):
    p = sp.run(["sh", tools/"transfer.sh", *args], capture_output=True,
               env=dict(os.environ, PATH=f"{root}:{os.environ['PATH']}", MODE=mode))
    assert p.returncode == result, (args, p.stdout, p.stderr)
    assert b"192.168." not in p.stdout+p.stderr
    return p.stdout


with tempfile.TemporaryDirectory() as w:
    root = Path(w)
    sp.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
            f'-DROOT="{root}"', tools/"observe.c", "-o", root/"observe"], check=True)
    assert all(v == -1 for k, v in observe().items() if k not in ("ms", "end_ms"))
    put("sys/class/net/wlan0/operstate", "up\n")
    put("sys/class/net/wlan0/statistics/rx_packets", "4294967400\n")
    put("sys/module/esp32_sdio/parameters/clockspeed", "5\n")
    put("sys/module/esp32_sdio/parameters/es_duplex_reads", "10\n")
    put("sys/module/esp32_sdio/parameters/es_tx_waits", "20\n")
    put("run/status.txt", "ssid=PRIVATE\nstatus=AP_ACTIVE\n")
    put("proc/esp32_sdio_h2c_obs", "status=ok\nraw_hex=PRIVATE\n")
    put("proc/interrupts", " 11: 21 22 dw-mci\n 13: 11 13 uart\n")
    put("proc/net/arp", "192.168.4.2 0x1 0x2 11:22 * wlan0\n192.168.4.5 0x1 0x0 11:22 * wlan0\n"
        "192.168.4.3 0x1 0x2 11:22 * eth0\n")
    put("proc/net/udp", "5: 00000000:0043 00000000:0000 07 00000000:00000000\n")
    put("proc/net/tcp", "0: 0104A8C0:1389 0204A8C0:FA02 01 00002000:00000004\n"
        "1: 0104A8C0:FA02 0204A8C0:1389 01 00001000:00000002\n"
        "2: 0104A8C0:0016 0204A8C0:FA01 01 00009000:00000000\n"
        "3: 0104A8C0:1389 00000000:0000 0A 00000000:00000010\n")
    assert observe()["cmd52"] == -1
    a = observe("--cmd52")
    assert a["cmd52"] == a["status"] == a["link"] == a["udp67"] == 1 and a["udp68"] == 0
    assert a["streams"] == 2 and a["tx_queue"] == 12288 and a["rx_queue"] == 6
    assert a["arp_ok"] == a["arp_pending"] == 1 and a["mmc_irq"] == 43
    assert a["duplex_reads"] == 10 and a["mhz"] == 5 and a["rx_packets"] == 4294967400
    with (root/"run.csv").open("w") as f:
        writer = csv.DictWriter(f, fieldnames=a)
        writer.writeheader()
        writer.writerow(a)
        writer.writerow(dict(a, ms=a["end_ms"]+1000, end_ms=a["end_ms"]+1005,
                             rx_packets=3, tx_waits=70, mmc_irq=46, duplex_reads=10))
    out = sp.check_output([sys.executable, "-B", tools/"report.py", root/"run.csv"], text=True)
    delta = next(csv.DictReader(StringIO(out)))
    assert delta["rx_pkt"] == delta["tx_pkt"] == "NA" and delta["irq"] == "3" and delta["duplex"] == "0"
    assert delta["tx_waits"] == "50" and delta["token_errors"] == "NA"
    put("nc", """#!/bin/sh
case "$*" in
  "-l -p 5001")
    if [ "$MODE" = short ]; then echo short; exit 0; fi
    dd if=/dev/zero bs=1024 count=10240 2>/dev/null ;;
  "192.168.4.1 5001") cat >/dev/null ;;
  *) exit 1 ;;
esac
[ "$MODE" != failed ]
""").chmod(0o755)
    assert b"rx done" in transfer("rx")
    transfer("rx", mode="short", result=1)
    transfer("rx", mode="failed", result=1)
    transfer("tx", "192.168.4.1")
    transfer("tx", "192.168.4.1", mode="failed", result=1)
    for bad in ("host", "-l", "192.168.4.31", "192.168.4.1 extra"):
        transfer("tx", bad, result=2)
print("PASS duplex windows, queues, redaction, counters and paired stream checks")
