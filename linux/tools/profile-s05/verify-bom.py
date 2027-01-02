#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Boot a fresh disposable M3-lab flash copy per test. Never touch a device."""
import argparse
from pathlib import Path
import subprocess as sp
import tempfile

from measure import digest, guest
from guest_probe import FAT, NEXT, instrument

# The shell is started via ::once only after all init scripts, including S05.
# Static markers only: guest logs may contain generated credentials.
CHECK = r"""#!/bin/sh
exec >/dev/ttyS0 2>/dev/null
echo
fail() { echo "MB_FAIL $1"; echo MB_DONE; exit 1; }
[ -s /run/.boot-flash-md5 ] && [ -f /run/.bootsync-seen ] || fail startup
[ ! -f /run/.boot-nosave ] || fail drive
[ "$(m5-config get lp_core)" = off ] || fail mode
[ "$(m5-config get lp_period)" = 08s ] || fail period
first=$(m5-config get deepsleep) || fail setting
case "$first" in
    yes) perm="0 1000 660" ;;
    no|nope) perm="0 0 600" ;;
    *) fail unexpected ;;
esac
for name in deep_sleep sleep_memory; do
    path="/sys/kernel/board/$name"
    [ -e "$path" ] || fail sysfs
    [ "$(stat -c '%u %g %a' "$path")" = "$perm" ] || fail permissions
done
echo MB_PRIVATE_OK
echo "MB_POLICY_${first}_OK"
echo MB_DONE
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("image", type=Path)
    parser.add_argument("--cache", type=Path, default=Path("p4-cache"))
    parser.add_argument("--all", action="store_true", help="also boot duplicate-key cases")
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    print(args.board, "input", digest(args.image.read_bytes()), flush=True)
    with tempfile.TemporaryDirectory() as wd:
        raw = instrument(args.board, args.image, Path(wd), CHECK)
    cases = [("no", "")]
    if args.all:
        cases.extend([("yes", "no"), ("no", "yes"), ("nope", "yes")])
    for first, second in cases:
        cfg = f"\ufeff\tdeepsleep \t= {first} \t\r\nlp_core=off\r\nlp_period=08s"
        if second:
            cfg += "\r\ndeepSleepX=yes\r\ndeepsleep=" + second
        with tempfile.TemporaryDirectory() as wd:
            fat, src = Path(wd) / "boot.img", Path(wd) / "config.txt"
            fat.write_bytes(raw[FAT:NEXT])
            src.write_bytes(cfg.encode("utf-8"))
            sp.run(["mcopy", "-o", "-i", fat, src, "::config.txt"], check=True)
            data = raw[:FAT] + fat.read_bytes() + raw[NEXT:]
        guest(args.cache, data, check=f"MB_POLICY_{first}_OK".encode())
        print("PASS", first, second or "none", "both attributes", flush=True)


if __name__ == "__main__":
    main()
