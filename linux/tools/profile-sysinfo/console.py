#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run sysinfo from each real init console redirected to UART0 in ESP Emulator."""
import argparse
import os
from pathlib import Path
import select
import subprocess as sp
import tempfile
import time

from guest import build, p4


FIELDS = (b"== release ==", b"kernel: Linux ", b"riscv32 GNU/Linux",
          b"== uptime / load ==", b"== memory (kB) ==", b"MemTotal:",
          b"MemFree:", b"MemAvailable:", b"== nommu pool (bytes) ==",
          b"== wake (deep sleep) ==", b"== wi-fi ==", b"== usb lun ==",
          b"== recent kernel log ==", b"== last crash ==")
READY, PROMPT = p4.READY.encode(), p4.PROMPT.encode()


def drive(raw, tty, wd, timeout, lun):
    (wd / "p4.bin").write_bytes(p4.uart_image(raw, p4.console_boot(tty)))
    cmd = p4.COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin", "--rom", "rev0.elf",
                       "--efuse", "rev1.3.efuse", "--psram-size", "32M", "--console", "uart0"]
    deadline = time.monotonic() + timeout
    buf = bytearray()

    def expect(*tokens):
        while True:
            for token in tokens:
                at = buf.find(token)
                if at >= 0:
                    del buf[:at + len(token)]
                    return token
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([proc.stdout], [], [], left)[0]:
                raise TimeoutError(f"{tty} waiting for {tokens[0][:32]!r}")
            data = os.read(proc.stdout.fileno(), 4096)
            if not data:
                raise EOFError(f"{tty} closed before {tokens[0][:32]!r}")
            buf.extend(data)
            if len(buf) > 1024 * 1024:
                raise ValueError(f"{tty} output exceeded test bound")

    def send(data):
        proc.stdin.write(data)
        proc.stdin.flush()

    # First-boot output may include credentials. Never log the byte stream.
    with sp.Popen(cmd, cwd=wd, stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.DEVNULL) as proc:
        try:
            expect(b"\nTEST_TERMS_OK")
            print("console redirected", tty, flush=True)
            ready = expect(READY, PROMPT)
            print("console ready", tty, flush=True)
            send(b"s")
            if ready == READY:
                expect(PROMPT)
            send(b"ysinfo\r")

            def success():
                expect(PROMPT)
                send(b"echo SI_DONE_$?\r")
                expect(b"\nSI_DONE_0")
                expect(PROMPT)

            for field in FIELDS:
                expect(field)
                if field == b"== usb lun ==":
                    expect(b"\n" + lun.encode("ascii"))
            success()
            print("PASS", tty, "sysinfo", lun, flush=True)
            send(b"/previous\r")
            expect(b"== usb lun ==")
            expect(b"\n" + lun.encode("ascii"))
            expect(b"== last crash ==")
            success()
            print("PASS", tty, "previous", lun, flush=True)
            send(b"/usr/sbin/usb-lun state 2>/dev/null || echo unavailable\r")
            expect(b"\n" + lun.encode("ascii"))
            success()
            print("PASS", tty, "usb-lun state", lun, flush=True)
            # Bind a synthetic, unterminated status over the guest's own
            # file for one invocation. The entire flash copy is disposable.
            for command in (b"printf SI_%017000d_Z 0 >/tmp/long-status",
                            b"test -e /run/status.txt || touch /run/status.txt",
                            b"mount -o bind /tmp/long-status /run/status.txt"):
                send(command + b"\r")
                success()
            send(b"sysinfo\r")
            for field in FIELDS:
                if field == b"== usb lun ==":
                    field = b"SI_" + b"0" * 17000 + b"_Z" + field
                expect(field)
            success()
            send(b"umount /run/status.txt\r")
            success()
        finally:
            proc.kill()
            proc.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("stamp", "tab5"))
    parser.add_argument("image", type=Path)
    parser.add_argument("binaries", type=Path)
    parser.add_argument("--cache", type=Path, default=Path("p4-cache"))
    parser.add_argument("--timeout", type=int, default=480, help="seconds per console")
    args = parser.parse_args()
    args.mode = "console"
    args.cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        wd = Path(tmp)
        raw = build(args, wd)
        if p4.MODELS[args.board].encode() + b"\0" not in raw[0xf10000:0xf20000]:
            raise ValueError("board does not match DTB")
        p4.unpack(p4.asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",
                  wd / "esp-emu")
        (wd / "esp-emu").chmod(0o700)
        p4.unpack(p4.asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd / "rev0.elf")
        (wd / "rev1.3.efuse").write_bytes(p4.EFUSE)
        (wd / "settings.json").write_text('{"autoupdate":false}\n')
        for tty in (("ttyGS1", "tty1") if args.board == "tab5" else ("ttyGS1",)):
            drive(raw, tty, wd, args.timeout, "host-owned" if args.board == "stamp" else "unavailable")
            print("PASS", args.board, tty, "sysinfo x2, 17000 digits", flush=True)


if __name__ == "__main__":
    main()
