#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Summarize one board's counters without inferring simultaneous clock origins."""
import csv
from pathlib import Path
import sys


def summarize(path):
    with path.open() as src:
        rows = [{k: int(v) for k, v in row.items()} for row in csv.DictReader(src)]
    start = rows[0]["ms"]
    if len(rows) < 2:
        raise ValueError("need at least two samples")
    print("elapsed_ms,window_ms,rx_pkt,tx_pkt,rx_B,tx_B,irq,duplex,tx_waits,token_errors,tx_no_credit,link,status,"
          "udp67,udp68,arp_ok,arp_pending,streams,tx_queue,rx_queue")
    for a, b in zip(rows, rows[1:]):
        if not (start <= a["ms"] <= a["end_ms"] < b["ms"] <= b["end_ms"]):
            raise ValueError("overlapping or non-monotonic samples")
        # A wrap, unload/reload or missing file is never reported as a zero delta.
        deltas = [b[k] - a[k] if b[k] >= a[k] >= 0 else "NA" for k in
                  ("rx_packets", "tx_packets", "rx_bytes", "tx_bytes", "mmc_irq", "duplex_reads",
                   "tx_waits", "token_errors", "tx_no_credit")]
        print(b["ms"] - start, b["ms"] - a["ms"], *deltas,
              *(b[k] for k in ("link", "status", "udp67", "udp68", "arp_ok",
                               "arp_pending", "streams", "tx_queue", "rx_queue")), sep=",")


if __name__ == "__main__":
    summarize(Path(sys.argv[1]))
