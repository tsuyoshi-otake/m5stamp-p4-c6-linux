#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Repack a trusted M3-lab image in a temporary directory. No hardware access."""
from pathlib import Path
import argparse
import hashlib
import re
import shutil
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import p4linux as p4

NORMAL_INIT = ("live", "persist", "drive")
START, END = 0x810000, 0xf10000
COMMAND = ("export PATH=/bin:/sbin:/usr/bin:/usr/sbin; /etc/init.d/S00mounts; "
           "mount -t tmpfs none /tmp; mount -t tmpfs none /run; "
           "/bin/sh /bootcase >/dev/ttyS0 2>&1; echo MB_DONE >/dev/ttyS0; exec /bin/sh")


def build(args, wd):
    raw = args.image.read_bytes()
    if len(raw) != 16 << 20 or raw[START:START+4] != b"hsqs":
        raise ValueError("expected M3-lab 16 MiB flash layout")
    root = wd / "root"
    sp.run(["unsquashfs", "-quiet", "-no-progress", "-o", str(START), "-d", root,
            args.image], check=True, stdout=sp.DEVNULL)

    def put(src, path):
        dst = root / path
        if not dst.resolve().is_relative_to(root) or dst.is_symlink():
            raise ValueError(path)
        shutil.copyfile(src, dst)
        dst.chmod(0o755)

    board = root / "usr/lib/board"
    tool = root / "usr/bin/m5-config"
    if tool.is_symlink() or not tool.read_bytes().startswith(b"#!"):
        raise ValueError("expected the legacy m5-config script in the input image")
    tool.rename(board / "m5-config-legacy")
    tool.symlink_to("../lib/board/m5-config-cli")
    for name in ("m5-config-cli", "m5-config-menu", "m5-config-write"):
        put(args.binaries / name, "usr/lib/board/" + name)
    put(args.binaries / "m5sh", "usr/bin/m5sh")
    put(args.binaries / "console-wait", "usr/sbin/console-wait")
    if args.mode in NORMAL_INIT:
        script = {"live": "bootcheck.sh", "persist": "persist.sh", "drive": "drivecheck.sh"}
        put(HERE / script[args.mode], "bootcheck")
        with (root / "etc/inittab").open("a") as table:
            table.write("\n::once:/bin/sh /bootcheck\n")
    else:
        (root / "previous").symlink_to("usr/lib/board/m5-config-legacy")
        sp.run(["mcopy", "-i", root / "etc/board/boot-template.img", "::config.txt",
                root / "fixture"], check=True)
        if args.mode == "bench":
            for name in ("bench", "zbs"):
                put(args.binaries / name, name)
            put(HERE / "measure.sh", "bootcase")
        else:
            put(HERE.parent / "profile-runtime.sh", "profile")
            put(HERE / "profile.sh", "bootcase")

    squash = wd / "root.sq"
    sp.run(["mksquashfs", root, squash, "-comp", "lz4", "-Xhc", "-b", "32k",
            "-noappend", "-all-root", "-processors", "3", "-no-progress", "-quiet"],
           stdout=sp.DEVNULL, check=True)
    if squash.stat().st_size > END - START:
        raise ValueError("rootfs too large")
    raw = raw[:START] + squash.read_bytes().ljust(END - START, b"\xff") + raw[END:]
    return raw if args.mode in NORMAL_INIT else p4.uart_image(raw, COMMAND)


def run(args, wd):
    raw = build(args, wd)
    print(hashlib.sha256(raw).hexdigest(), flush=True)
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    (wd / "p4.bin").write_bytes(raw)
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "uart0",
                       "--timeout", "1200s", "--exit-on", "MB_DONE"]
    if args.mode == "persist":
        # Only the disposable p4.bin is writable. Reconnect the built-in USB
        # host on the second boot to read back the saved settings.
        (wd / "empty.json").write_text('{"parts":{}}')
        capture(wd, cmd + ["--save-state", "--usb-host", "cosim", "--cosim-board", "empty.json"],
                {"MB_SAVE 0", "MB_SAVED", "MB_DONE"})
        capture(wd, cmd, {"MB_REBOOT_READ_OK", "MB_DONE"})
        return
    required = {"MB_DONE"}
    if args.mode == "live":
        required.update(("MB_LOCAL_OK", "MB_SSH_OK"))
    elif args.mode == "drive":
        required.update(("MB_HOST", "MB_BUSY", "MB_RC 1"))
    else:
        required.add("MB_EXIT 0")
    capture(wd, cmd, required)


def capture(wd, cmd, required):
    with sp.Popen(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as proc:
        for line in proc.stdout:
            row = line.decode("ascii", "replace").strip().removeprefix("UU")
            if re.fullmatch(r"(?:MB[_ ]|PERF |POOL |PASS )[a-zA-Z0-9_ .,=-]+", row):
                print(row, flush=True)
                required.discard(row)
                if row.startswith("MB_FAIL"):
                    proc.terminate()
                    raise SystemExit("guest check failed")
        if proc.wait() or required:
            raise SystemExit(f"incomplete run, missing {sorted(required)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("bench", "profile", *NORMAL_INIT))
    parser.add_argument("image", type=Path)
    parser.add_argument("binaries", type=Path)
    parser.add_argument("--cache", type=Path, default=Path("p4-cache"))
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
