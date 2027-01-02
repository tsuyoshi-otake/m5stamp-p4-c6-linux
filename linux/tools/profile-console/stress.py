#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Cycle one real init console on a temporary UART0 mapping. No raw UART log."""
import argparse
import hashlib
import os
from pathlib import Path
import select
import subprocess as sp
import tempfile
import time

from guest import p4

READY = p4.READY.encode()
PROMPT = p4.PROMPT.encode()


def cycle(args, wd):
    raw = args.image.read_bytes()
    if p4.MODELS[args.board].encode() + b"\0" not in raw[0xf10000:0xf20000]:
        raise ValueError("board does not match DTB")
    print(args.board, args.tty, hashlib.sha256(raw).hexdigest(), flush=True)
    (wd / "p4.bin").write_bytes(p4.uart_image(raw, p4.console_boot(args.tty)))
    p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
              wd / "esp-emu")
    (wd / "esp-emu").chmod(0o700)
    p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
    (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
    (wd / "settings.json").write_text('{"autoupdate":false}\n')
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "uart0"]
    buf = bytearray()

    def expect(token, timeout=120):
        end = time.monotonic() + timeout
        while token not in buf:
            left = end - time.monotonic()
            if left <= 0 or not select.select([proc.stdout], [], [], left)[0]:
                raise TimeoutError(f"missing {token!r}")
            data = os.read(proc.stdout.fileno(), 4096)
            if not data or len(buf) > 1024 * 1024:
                raise ValueError("UART failure")
            buf.extend(data)
            if p4.PANIC.search(buf.decode("ascii", "replace")):
                raise ValueError("guest failure")
        del buf[:buf.index(token) + len(token)]

    def send(data):
        proc.stdin.write(data)
        proc.stdin.flush()

    with sp.Popen(cmd, cwd=wd, stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.DEVNULL) as proc:
        try:
            expect(b"\nTEST_TERMS_OK", 480)
            expect(READY, 480)
            for i in range(100):
                command = f"echo cycle_$(({i}+1000))\r".encode()
                if i % 3 == 0:
                    send(command[:1])
                    expect(PROMPT)
                    send(command[1:])
                elif i % 3 == 1:
                    send(command)
                else:
                    send(b"\r")
                    expect(PROMPT)
                    send(command)
                expect(f"\ncycle_{i+1000}".encode())
                expect(PROMPT)
                if i == 0:
                    send(b"kill -HUP 1\r")
                    expect(PROMPT)
                send(b"exit\r")
                expect(READY)
                if i % 10 == 9:
                    print("completed", i+1, flush=True)
        finally:
            proc.kill()
            proc.wait()
    print("PASS", args.board, args.tty)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("tty", choices=("ttyGS1", "tty1"))
    parser.add_argument("image", type=Path)
    parser.add_argument("--cache", type=Path, default=Path("p4-cache"))
    args = parser.parse_args()
    if args.board == "stamp" and args.tty == "tty1":
        parser.error("Stamp has no panel")
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        cycle(args, Path(tmp))
