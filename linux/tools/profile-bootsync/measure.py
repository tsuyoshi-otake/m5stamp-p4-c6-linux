#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Repack a trusted M3-lab flash in a disposable directory, boot stock init."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tempfile
import threading

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import p4linux as p4

START, END = 0x810000, 0xf10000
# A first-boot console can contain generated credentials. Never write the
# stream itself, even on failure. Accept only the fields printed by the probe.
RECORD = re.compile(
    r"IDLE (?:start \d+ warmup 65 seconds 50 wait fifo|(?:before|after) (?:"
    r"(?:process|sched) \d+ \((?:init|sh|syslogd|mdnsd|console-wait|respawn|inetd|udhcpc|udhcpd|"
    r"bootsyncd|S40network|probe|other)\) \d+(?:\.\d+)?(?: \d+)?|"
    r"pool (?:total|largest_free|alloc_fail|fallback|user_denied|system_alloc_fail|used) \d+|"
    r"(?:waits|voluntary|wakeups|probe_vsize|used_without_probe|vsize_without_probe|ctxt|processes) \d+|"
    r"MemAvailable \d+ kB|wlan0 (?:absent|present)|uptime \d+\.\d+ \d+\.\d+|cpu[01]?(?: +\d+){8,10}))$"
)
EXTRA = r'''
		if [ "$name" = '(bootsyncd)' ]; then
			if [ -r /run/.bootsync-wakes ] && read -r wakes < /run/.bootsync-wakes && number "$wakes"; then
				echo "IDLE $phase waits $wakes"
			fi
			while read -r field count; do
				if [ "$field" = voluntary_ctxt_switches: ] && number "$count"; then
					echo "IDLE $phase voluntary $count"
				fi
			done < "/proc/$pid/status"
			while read -r field colon count; do
				if [ "$field" = se.statistics.nr_wakeups ] && number "$count"; then
					echo "IDLE $phase wakeups $count"
				fi
			done < "/proc/$pid/sched"
		fi
'''


def build(args, wd):
    raw = args.image.read_bytes()
    if len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs":
        raise ValueError("expected M3-lab 16 MiB flash layout")
    dtb = raw[END:END+65536]
    if p4.MODELS[args.board].encode() + b"\0" not in dtb or b"init=/sbin/init" not in dtb:
        raise ValueError("board or init does not match DTB")
    root = wd / "root"
    sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
            args.image], check=True, stdout=sp.DEVNULL)

    def install(binary, name):
        dst = root / "usr/lib/board" / name
        if not dst.resolve().is_relative_to(root) or dst.is_symlink():
            raise ValueError(name)
        if binary.read_bytes()[:4] != b"bFLT":
            raise ValueError("expected bFLT")
        shutil.copyfile(binary, dst)
        dst.chmod(0o755)

    if args.sysinfo:
        cmd = root / "usr/sbin/sysinfo"
        if cmd.is_symlink() or not cmd.read_bytes().startswith(b"#!/bin/sh"):
            raise ValueError("expected shell sysinfo")
        cmd.unlink()
        cmd.symlink_to("../lib/board/sysinfo")
        install(args.sysinfo, "sysinfo")
    install(args.binary, "bootsyncd")
    script = (HERE.parent / "profile-idle.sh").read_text()
    marker = 'if [ "$pid" != "$$" ]; then scheduler "$pid" "$name"; fi'
    if script.count(marker) != 1:
        raise ValueError("unexpected idle probe")
    # Keep the non-instrumented image identical to the recorded benchmark.
    # Counter builds use a subdirectory to avoid notifying their own /run watch.
    extra = EXTRA
    if args.count:
        extra = extra.replace("/run/.bootsync-wakes", "/run/.bootsync-probe/wakes")
    with (root / "probe").open("x") as probe:
        probe.write(script.replace(marker, marker + extra))
    with (root / "etc/inittab").open("a") as init:
        init.write("\n::once:/bin/sh /probe 65 50\n")

    squash = wd / "root.sq"
    sp.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "2", "-no-progress", "-quiet",
            "-all-time", "1700000000", "-mkfs-time", "1700000000"],
           stdout=sp.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    return raw[:START] + squash.read_bytes().ljust(END - START, b"\xff") + raw[END:]


def run(args, wd):
    raw = build(args, wd)
    print("IMAGE", args.board, hashlib.sha256(raw).hexdigest(),
          hashlib.sha256(args.binary.read_bytes()).hexdigest(), flush=True)
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    (wd / "p4.bin").write_bytes(raw)
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "usb-jtag",
                       "--timeout", "900s", "--exit-on", "IDLE_SAMPLE_COMPLETE"]
    complete = panic = False
    with sp.Popen(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as proc:
        guard = threading.Timer(960, proc.kill)
        guard.start()
        try:
            for raw_line in proc.stdout:
                line = raw_line.decode("ascii", "replace").strip()
                if p4.PANIC.search(line):
                    panic = True
                source = re.search(r"\[bootsync\] events files=([01]) link=([01]) usb=([012])\b", line)
                if source:
                    print("SOURCES", *source.groups(), flush=True)
                # A waiting console may have emitted a prompt without a newline.
                row = RECORD.search(line)
                if row:
                    print(row.group(), flush=True)
                if "IDLE_SAMPLE_COMPLETE" in line:
                    complete = True
            status = proc.wait()
        finally:
            guard.cancel()
            if proc.poll() is None:
                proc.kill()
    if status or panic or not complete:
        raise SystemExit(f"guest incomplete (status {status})")
    print("IDLE_SAMPLE_COMPLETE")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("image", type=Path)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--sysinfo", type=Path)
    parser.add_argument("--count", action="store_true", help="use the instrumented counter build")
    parser.add_argument("--cache", type=Path, default=Path("p4-cache"))
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
