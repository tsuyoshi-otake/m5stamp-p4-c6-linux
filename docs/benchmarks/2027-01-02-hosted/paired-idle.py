#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Pair a disposable lab flash image with C6 and sample idle tasks after AP startup."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess as sp
import sys
import tempfile
import threading

repo = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(repo / "tools"))
import p4linux as p4

sys.path.insert(0, str(repo / "linux/tools/profile-bootsync"))
from measure import RECORD

UDP = """
    present=absent
    while read -r slot addr rest; do
        case "$addr" in *:0043) present=present; break ;; esac
    done </proc/net/udp
    echo "IDLE $phase udp67 $present"
"""


def measure(wd, args):
    raw = args.image.read_bytes()
    start, end = 0x810000, 0xf10000
    if len(raw) != 16 << 20 or raw[start:start + 4] != b'hsqs' or (
            p4.MODELS[args.board].encode() + b'\0' not in raw[end:end + 65536]):
        raise ValueError("wrong board or layout")
    # Root-only disposable image. Keep the same restricted extraction
    # permissions for both samples. Never flash this instrumented copy.
    root = wd / 'root'
    sp.run(['unsquashfs', '-q', '-no-progress', '-processors', '1', '-o', str(start),
            '-d', root, args.image], check=True, stdout=sp.DEVNULL, umask=0o077)
    with (root / 'probe').open('xb') as probe:
        script = (repo / 'linux/tools/profile-idle.sh').read_text()
        script = script.replace('pause "$warm"', 'read -r now rest </proc/uptime\n'
                              'left=$((180 - ${now%%.*}))\n'
                              '[ "$left" -ge 65 ] || left=65\npause "$left"')
        # The first process scan can grow hush by two pages between
        # reading the probe's own stat and the pool. Prime before waiting.
        if not args.cold_scan:
            script = script.replace('read -r now rest </proc/uptime',
                                  'memory prime >/dev/null\nread -r now rest </proc/uptime')
        mark = 'echo "IDLE $phase wlan0 $wlan"'
        if script.count(mark) != 1 or script.count('pause "$left"') != 1:
            raise ValueError("unexpected idle probe")
        probe.write(script.replace(mark, mark + UDP).encode())
    with (root / 'etc/inittab').open('a') as init:
        init.write('\n::once:/bin/sh /probe 65 50\n')
    sp.run(['mksquashfs', root, wd / 'sq', '-noappend', '-all-root', '-processors', '1', '-quiet',
            '-pseudo-override', '-p', 'home/m5 m 755 1000 1000', '-p', 'var/www m 755 33 33',
            '-no-progress', '-comp', 'lz4', '-Xhc', '-b', '32k', '-all-time', '1700000000',
            '-mkfs-time', '1700000000'], check=True, stdout=sp.DEVNULL)
    sq = (wd / 'sq').read_bytes()
    if len(sq) > end - start:
        raise ValueError("too large")
    data = raw[:start] + sq.ljust(end - start, b'\xff') + raw[end:]
    args.c6_elf = None
    p4.prepare_wasm(wd, args)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    (wd / "p4.bin").write_bytes(p4.verbose_boot(data))
    (wd / "c6.bin").write_bytes(p4.c6_flash(args.cache))
    bridge = wd / 'p4-sdio.mjs'
    src = bridge.read_text()
    a = src.index("if (chip === 'P4' && (line.startsWith('~ # ')")
    b = src.index("process.stdout.write('',", a)
    bridge.write_text(src[:a] + "if (chip === 'P4' && line === 'IDLE_SAMPLE_COMPLETE') {\n      " + src[b:])
    print("INPUT", args.board, hashlib.sha256(raw).hexdigest(), flush=True)
    for filename in ("p4.bin", "c6.bin", "p4-sdio.mjs"):
        print("SHA256", filename, hashlib.sha256((wd / filename).read_bytes()).hexdigest(), flush=True)
    seen = set()
    tokens = {"interface": p4.NETWORK, "ap": "M3-lab: SoftAP started",
            "dhcp": "M3-lab: udhcpd ready on wlan0", "done": "IDLE_SAMPLE_COMPLETE"}
    with sp.Popen(['node', bridge, args.board], cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE,
                  stderr=sp.STDOUT) as proc:
        timer = threading.Timer(2100, proc.kill)
        timer.start()
        try:
            for rawline in proc.stdout:
                line = rawline.decode("ascii", "replace").strip()
                if p4.PANIC.search(line):
                    raise ValueError("panic")
                if not line.startswith("P4 "):
                    continue
                line = line[3:].strip()
                if "udhcpd launch requested but not ready" in line:
                    print("EVENT dhcp_pending", flush=True)
                for key, token in tokens.items():
                    if token in line and key not in seen:
                        print("EVENT", key, flush=True)
                        seen.add(key)
                if RECORD.fullmatch(line) or re.fullmatch(
                        r"IDLE (before|after) udp67 (present|absent)", line):
                    print(line, flush=True)
            status = proc.wait()
        finally:
            timer.cancel()
            if proc.poll() is None:
                proc.kill()
    if status or seen != set(tokens):
        raise ValueError("incomplete AP/idle trace")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("board", choices=["stamp", "tab5"])
    ap.add_argument("image", type=Path)
    ap.add_argument("--cache", type=Path, required=True)
    ap.add_argument("--cold-scan", action="store_true", help="omit the initial unrecorded scan")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        measure(Path(tmp), args)
