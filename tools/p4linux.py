#!/usr/bin/env python3
"""ESP32-P4 Linux smoke tests for M5Stamp and Tab5. Linux x86_64, Python 3.9+, curl, Node 24 for SDIO."""
import argparse
import gzip
import hashlib
from pathlib import Path
import os
import platform
import select
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import time

ASSETS = {
    "wasm": (
        "https://github.com/espressif/esp-emulator/releases/download/v1.7.0/esp-emu-1.7.0-wasm.tar.gz",
        "de48ea776db8b91761fbb6391e6da060d19b20170d7da05eba759cfac81702b1",
    ),
    "c6": (
        "https://github.com/espressif/esp-hosted/releases/download/release/ng-1.0.6/release.ng-1.0.6.tgz",
        "224e326d0f8c7450a834900db0d3ff078ce1801af855daea126a3d240ca8bf5c",
    ),
    "emu": (
        "https://github.com/espressif/esp-emulator/releases/download/v1.7.0/esp-emu-1.7.0-x86_64-unknown-linux-gnu.tar.gz",
        "1f76d0a7857846cbbb5d2f0c2ab56bc1c3109097722e003b859b9c6b544dc95d",
    ),
    "stamp": (
        "https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux/releases/download/v0.6.11/m5stamp-p4-c6-linux-smp-v0.6.11-16mb.bin.gz",
        "ec5e0054176429024a3583380edc122b46277011d5a7119d7ef6bd99eda59667",
    ),
    "tab5": (
        "https://github.com/tsuyoshi-otake/m5stack-tab5-linux/releases/download/v0.8.13/m5stack-tab5-linux-smp-v0.8.13-16mb.bin.gz",
        "ff2bd7bfe6c9de05f9a49a9ac6f3d673e087660d7f62437066cdcb283f76b90d",
    ),
    "rom": (
        "https://github.com/espressif/esp-rom-elfs/releases/download/20241011/esp-rom-elfs-20241011.tar.gz",
        "921f000164a421c7628fbfee55b173384aafaa51883adc65cd27bf9b0af9e9a9",
    ),
}
IMAGES = {
    "stamp": "30613add6a519ea5ed50e4647bc586979e6766074767cd9af158de0a22a18c0c",
    "tab5": "c6e24347e9d2dd565f5a0895927619bf9424577b35e3099b8fef243b2d2bc78e",
}
MODELS = {"stamp": "Stamp-P4 Rev0.15 (M1)", "tab5": "M5Stack Tab5"}
# Layout from esp-emulator v1.7.0 tools/make-efuse.py for esp32p4 --chip-rev 1.3.
# This byte string supplies virtual silicon settings to esp-emu only.
EFUSE = bytes(24) + bytes.fromhex("010000c40a24000013") + bytes(303)
SHELL = ("export PATH=/bin:/usr/bin:/sbin:/usr/sbin; mount -t proc proc /proc; "
         "mount -t sysfs sysfs /sys; mount -t tmpfs tmpfs /tmp; "
         "echo UART_READY > /dev/ttyS0; exec /bin/sh -i </dev/ttyS0 >/dev/ttyS0 2>&1")
COMMANDS = [
    ("~ # ", "uname -a; cat /sys/devices/system/cpu/online; id"),
    ("uid=0", "echo tmp_$(uname -m) >/tmp/t && cat /tmp/t"),
    ("tmp_riscv32", 'python3 -c "import sys;print(sys.implementation.name,123*321)"'),
]

def verify(data, sha):
    if hashlib.sha256(data).hexdigest() != sha:
        raise ValueError("SHA-256 mismatch. Stopping before use.")

def asset(key, cache):
    url, sha = ASSETS[key]
    target = cache / url.rsplit("/", 1)[1]
    if not target.is_file():
        print("Downloading", target.name, flush=True)
        with tempfile.TemporaryDirectory(dir=cache) as tmpdir:
            tmp = Path(tmpdir) / "asset"
            subprocess.run(["curl", "-q", "--fail", "--silent", "--show-error",
                            "--location", "--proto", "=https", "--retry", "2",
                            "--max-time", "180", "-o", str(tmp), url], check=True)
            verify(tmp.read_bytes(), sha)
            tmp.replace(target)
    verify(target.read_bytes(), sha)
    return target

def unpack(archive, name, target):
    with tarfile.open(archive, "r:gz") as tar:
        member = tar.getmember(name)
        if not member.isfile():
            raise ValueError("Not a regular archive member")
        target.write_bytes(tar.extractfile(member).read())

def uart_image(raw, command=SHELL):
    """Rewrite /chosen/bootargs in a temporary DTB. All other partitions stay identical."""
    start = 0xf10000
    size = 0x10000
    tree = bytearray(raw[start:start+size])
    if len(tree) != size:
        raise ValueError("Truncated device tree partition")
    h = list(struct.unpack_from(">10I", tree))
    i = tree.index(b"earlycon=")
    token, n, name = struct.unpack_from(">III", tree, i-12)
    if (h[0] != 0xd00dfeed or token != 3 or tree[h[3]+name:h[3]+name+9] != b"bootargs\0"
            or not h[4] < h[2] < i < h[3] or h[1] > size):
        raise ValueError("Unexpected DTB layout")
    old = bytes(tree[i:i+n])
    if old.count(b"init=/sbin/init") != 1 or not old.endswith(b"\0"):
        raise ValueError("Unexpected kernel arguments")
    new = old[:-1].replace(b"init=/sbin/init", b"init=/bin/sh").replace(b"loglevel=4", b"loglevel=7")
    new += b' -- -c "' + command.encode("ascii") + b'"\0'
    aligned = (n+3) & ~3
    padded = new + bytes(-len(new) % 4)
    change = len(padded) - aligned
    if change < 0 or h[1] + change > size:
        raise ValueError("DTB does not fit")
    tree[i:i+aligned] = padded
    for index in (1, 3, 9):  # totalsize, off_dt_strings, size_dt_struct
        h[index] += change
    struct.pack_into(">10I", tree, 0, *h)
    struct.pack_into(">I", tree, i-8, len(new))
    return raw[:start] + tree[:size] + raw[start+size:]

def clean(text):
    # Stock first boot reports generated credentials on the console. Never log these.
    lines = text.replace("\r", "").split("\n")
    return "\n".join("[credentials redacted]" if re.search(
        r"credential|pass(word|phrase|wd)|(?:ssid|psk)\s*[:=]|secret|private key", line, re.I) else line for line in lines)

C6_READY = "FW_SDIO_SLAVE: Using SDIO interface"
NETWORK = "M3-lab: wlan0 appeared"
PANIC = re.compile(r"Kernel panic|Oops:|BUG:|Guru Meditation Error|abort\(\) was called|Incompatible ESP Host-firmware"
                   r"|binfmt_flat: reloc outside program")
COMMON = ["./esp-emu", "--config", "settings.json", "--log-color", "never",
          "--net", "user,net=10.0.2.0/24"]


def c6_flash(cache):
    """Merge only the four SDIO members listed by Espressif's flash_cmd."""
    flash = bytearray(b"\xff" * (4 << 20))
    with tarfile.open(asset("c6", cache), "r:gz") as tar:
        for offset, name in [(0, "bootloader"), (0x8000, "partition-table"),
                             (0xd000, "ota_data_initial"), (0x10000, "network_adapter")]:
            member = tar.getmember("release:ng-1.0.6/esp32c6/sdio_only/" + name + ".bin")
            payload = tar.extractfile(member).read()
            flash[offset:offset+len(payload)] = payload
    verify(flash, "1bdd44ac2c822384818b3387691262dbcbde1f2a7a4c1cd2231bece2c12a73f6")
    return bytes(flash)


READY = "M5 console ready - type a command or press Enter"
PROMPT = "~ # "


def console_boot(tty):
    """Keep init and its real startup files. Route just one console to UART0."""
    if tty not in ("ttyGS1", "tty1"):
        raise ValueError("Unexpected console")
    return ("export PATH=/bin:/sbin:/usr/bin:/usr/sbin; mount -t tmpfs tmpfs /tmp && "
            f"sed s/^{tty}::/ttyS0::/ /etc/inittab >/tmp/terms && "
            "mount -o bind /tmp/terms /etc/inittab && umount /tmp && "
            "echo >/dev/ttyS0 && echo TEST_TERMS_OK >/dev/ttyS0 && exec /sbin/init")


def drive_console(cmd, wd, timeout, interactive):
    """Stop stock at either readiness signal. On UART test two real sessions."""
    end = time.monotonic() + timeout
    output = bytearray()
    offset = 0

    def expect(*strings):
        nonlocal offset
        while True:
            for token in strings:
                pos = output.find(token, offset)
                if pos >= 0:
                    offset = pos + len(token)
                    return token
            left = end - time.monotonic()
            if left <= 0 or not select.select([proc.stdout], [], [], left)[0]:
                raise TimeoutError
            data = os.read(proc.stdout.fileno(), 4096)
            if not data:
                raise EOFError
            output.extend(data)

    def send(data):
        proc.stdin.write(data)
        proc.stdin.flush()

    with tempfile.TemporaryFile() as errors, subprocess.Popen(
            cmd, cwd=wd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors) as proc:
        rc = 0
        try:
            if interactive:
                expect(b"\nTEST_TERMS_OK")
            ready = expect(READY.encode(), PROMPT.encode())
            if interactive:
                send(b"e")
                if ready == READY.encode():
                    expect(PROMPT.encode())
                send(b"cho FIRST_$((11+12))_$EDITOR; uname -sm\r")
                expect(b"\nFIRST_23_/bin/vi")
                expect(b"\nLinux riscv32")
                # Consume the prompt of the first session before testing respawn.
                expect(PROMPT.encode())
                send(b"exit\r")
                expect(ready)
                send(b"echo SECOND_$((31+12))\r")
                expect(b"\nSECOND_43")
        except (TimeoutError, EOFError, BrokenPipeError):
            rc = 1
        finally:
            proc.kill()
            proc.wait()
        errors.seek(0)
        return rc, bytes(output), errors.read()


def check_output(board, mode, log, *, require_dhcp=False):
    if mode == "c6":
        expected = ["network_adapter", "NG-1.0.6.0.1", C6_READY]
    elif mode == "console":
        # Kernel messages go to USB, not the test UART. The board model
        # is checked in the DTB before launch and uname runs in the shell.
        expected = ["\nTEST_TERMS_OK", "\nFIRST_23_/bin/vi", "\nLinux riscv32",
                    "\nSECOND_43", PROMPT]
    elif mode in ("stock", "sdio", "hosted"):
        expected = ["Linux version ", "Machine model: " + MODELS[board],
                    "ES_OVERLAY COMPLETE", "ES_BOOT_FAT OK:"]
        if mode in ("sdio", "hosted"):
            expected += [C6_READY, "NG-1.0.6.0.1", "FW_MAIN: Start Data Path",
                         "FW_MAIN: INIT Interface command", "ES_SDIO_LOAD_OK",
                         "mmc0: new SDIO card" if board == "stamp" else "mmc1: new SDIO card",
                         "C6 reset GPIO42 released" if board == "stamp" else "C6 reset GPIO15 released"]
            if board == "tab5":
                expected.append("C6 rail on")
            if mode == "hosted":
                expected.append(NETWORK)
    else:
        expected = ["UART_READY", "Linux (none) ", " SMP ", "riscv32 GNU/Linux",
                    "\n0-1\n", "uid=0(root)", "\ntmp_riscv32\n", "\nmicropython 39483"]
    errors = [test for test in expected if test not in log]
    if mode in ("sdio", "hosted"):
        for direction in ("read", "write"):
            if not re.search(rf"^BRIDGE CMD53 .* fn=1 dir={direction} .* ack=1 length=[1-9]\d* nonzero=1$", log, re.M):
                errors.append("CMD53 "+direction)
        if not re.search(r"^BRIDGE CMD52 count=\d+ ack=1$", log, re.M):
            errors.append("CMD52")
    if mode in ("stock", "sdio", "hosted"):
        prefix = "" if mode == "stock" else "P4 "
        if not any(line.startswith((prefix + PROMPT, prefix + READY)) for line in log.splitlines()):
            errors.append("Linux console ready")
    if PANIC.search(log):
        errors.append("guest failure")
    if mode == "hosted" and any(x in log for x in (
            "wlan0 did not appear", "network interface init failed", "Command[0x1] timed out")):
        errors.append("network initialization failed")
    if require_dhcp:
        if re.search(r'Command\[0x[0-9a-fA-F]+\] timed out|Failed to read data|RX counter unstable'
                     r'|CMD53 read/write error|^BRIDGE ERROR', log, re.M):
            errors.append("SDIO transfer failed despite AP startup")
        for marker in ("M3-lab: SoftAP started", "M3-lab: udhcpd ready on wlan0"):
            if not any(line.startswith("P4 " + marker) for line in log.splitlines()):
                errors.append(marker)
        if "AP_DHCP_FAILED" in log or "udhcpd launch requested but not ready" in log:
            errors.append("DHCP server startup failure")
    return errors


def save(path, data):
    text = clean(data.decode("utf-8", "replace"))
    path.write_text(text+"\n", encoding="utf-8")
    return text


def capture(cmd, wd, timeout):
    try:
        p = subprocess.run(cmd, cwd=wd, stdin=subprocess.DEVNULL, capture_output=True,
                           timeout=timeout+5)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as e:
        return 124, e.stdout or b"", e.stderr or b""


def prepare_wasm(wd, args):
    """Copy just the official runtime and the local board model into a private directory."""
    members = ["cosim.js", "sdio-bridge.js", "vendor/esp_cosim_pb.js", "package.json",
               "pkg/package.json", "pkg/esp_emu.js", "pkg/esp_emu_bg.wasm"]
    with tarfile.open(asset("wasm", args.cache), "r:gz") as tar:
        for name in members:
            target = wd / "www" / name
            target.parent.mkdir(parents=True, exist_ok=True)
            member = tar.getmember("esp-emu-1.7.0-wasm/www/" + name)
            if not member.isfile():
                raise ValueError("Not a regular WASM member")
            target.write_bytes(tar.extractfile(member).read())
    for script in ("p4-sdio.mjs", "p4-slc.mjs"):
        shutil.copyfile(Path(__file__).with_name(script), wd/script)
    if args.c6_elf:
        shutil.copyfile(args.c6_elf, wd/"c6.elf")


def emulator_dtb(raw, dtc, timers=None, *, zba=False):
    """Stage either an ISA trial or a timer control in the transient input."""
    start = 0xf10000
    size = int.from_bytes(raw[start+4:start+8], 'big')
    if not 40 <= size <= 65536:
        raise ValueError('invalid DTB size')
    data = raw[start:start+size]

    def convert(src, dst, blob):
        return subprocess.check_output([dtc, '-q', '-I', src, '-O', dst], input=blob)

    source = convert('dtb', 'dts', data)
    if timers:
        old = b'bootargs = "'
        flags = {'lowres': b'highres=off ', 'periodic': b'nohz=off highres=off '}
        new = old + flags[timers]
        if source.count(old) != 1 or b'nohz=' in source or b'highres=' in source:
            raise ValueError('missing or conflicting timer boot arguments')
    else:
        old = b'riscv,isa = "rv32imafc";'
        new = (b'riscv,isa = "rv32imafc_zba_zbb";' if zba else
               b'riscv,isa = "rv32imafc_zbb";')
        if (source.count(old) != 2 or b'riscv,isa-extensions' in source or
                any(source.count(cpu) != 1 for cpu in (b'cpu@0 {', b'cpu@1 {'))):
            raise ValueError('unexpected CPU declarations')
    rebuilt = convert('dts', 'dtb', source.replace(old, new))
    if (len(rebuilt) > 65536 or convert('dtb', 'dts', rebuilt).replace(new, old) != source or
            any(v != 255 for v in raw[start+size:start+len(rebuilt)])):
        raise ValueError('DTB overflow or unexpected changes')
    return raw[:start] + rebuilt + raw[start+len(rebuilt):]


def verbose_boot(raw):
    """Expose the card enumeration line without touching kernel, rootfs or init."""
    start = 0xf10000
    dtb = raw[start:start+0x10000]
    if dtb[:4] != bytes.fromhex("d00dfeed") or b"init=/sbin/init" not in dtb:
        raise ValueError("Expected the release DTB layout")
    i = dtb.index(b"earlycon=")
    end = dtb.index(b"\0", i)
    args = dtb[i:end].replace(b"loglevel=4", b"loglevel=7", 1)
    return raw[:start+i] + args + raw[start+end:]


def run(board, mode, wd, raw, args, tty=None):
    paired = mode in ("sdio", "hosted")
    if paired:
        (wd/"p4.bin").write_bytes(verbose_boot(raw))
        cmd = ["node", "p4-sdio.mjs", board]
        name = board+"-"+mode
    elif mode == "c6":
        cmd = COMMON + ["--chip", "esp32c6", "--firmware", "c6.bin"]
        if args.c6_elf:
            cmd += ["--elf", str(args.c6_elf.resolve(strict=True))]
        marker = C6_READY
        name = "c6"
    else:
        stock = mode == "stock"
        if mode == "console" and MODELS[board].encode() + b"\0" not in raw[0xf10000:0xf20000]:
            raise ValueError("Board model does not match the image DTB")
        command = console_boot(tty) if mode == "console" else SHELL
        (wd/"p4.bin").write_bytes(raw if stock else uart_image(raw, command))
        cmd = COMMON + ["--chip", "esp32p4", "--firmware", "p4.bin",
                        "--rom", "rev0.elf", "--efuse", "rev1.3.efuse",
                        "--psram-size", "32M", "--console", "usb-jtag" if stock else "uart0"]
        if mode == "shell":
            print("Temporary UART0 shell. Close the terminal to stop.", flush=True)
            try:
                return subprocess.call(cmd, cwd=wd) == 0
            except KeyboardInterrupt:
                return True
        if mode == "check":
            for trigger, command in COMMANDS:
                cmd += ["--inject-on", trigger, "--inject", command + r"\n"]
        marker = "micropython 39483"
        name = board+"-"+mode+("-"+tty if tty else "")
    if not paired and mode not in ("stock", "console"):
        cmd += ["--exit-on", marker, "--timeout", str(args.timeout)+"s"]
    print(name, "starting", flush=True)
    start = time.monotonic()
    if mode in ("stock", "console"):
        rc, data, err = drive_console(cmd, wd, args.timeout, mode == "console")
    else:
        rc, data, err = capture(cmd, wd, args.timeout)
    path = args.logs / (name+".log")
    log = save(path, data)
    missing = check_output(board, mode, log, require_dhcp=args.require_dhcp)
    ok = rc == 0 and not missing
    if paired:
        if "wlan0 did not appear" in log or "network interface init failed" in log:
            print("Network initialization failed. SDIO traffic alone does not validate Wi-Fi.")
        for label, token in (("card", "new SDIO card"), ("wlan0", NETWORK),
                             ("AP", "M3-lab: SoftAP started"), ("DHCP", "M3-lab: udhcpd ready on wlan0")):
            print(label, "observed" if token in log else "unconfirmed")
    print(name, "PASS" if ok else "FAIL", f"{time.monotonic()-start:.1f}s", path, flush=True)
    if not ok:
        print("exit", rc, "missing", missing, clean(err.decode("utf-8", "replace"))[-450:], file=sys.stderr)
    return ok


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("board", choices=["stamp", "tab5", "both"], default="both", nargs="?")
    p.add_argument("--mode", choices=["all","stock","check","shell","console","c6","sdio","hosted"], default="all",
                   help="all runs stock and check. console tests first input and exit via UART0. c6 tests the slave, sdio tests the two-way handshake, hosted also requires wlan0.")
    p.add_argument("--timeout", type=int, default=240, help="seconds per automated test")
    p.add_argument("--cache", type=Path, default=Path.home()/".cache"/"p4linux-emu")
    p.add_argument("--logs", type=Path, default=Path("p4-results"))
    p.add_argument("--image", type=Path, help="local merged 16 MiB P4 .bin for one board")
    p.add_argument("--c6-image", type=Path, help="local C6 merged flash image (SDIO NG)")
    p.add_argument("--c6-elf", type=Path, help="matching network_adapter.elf for a local C6 build")
    p.add_argument("--require-dhcp", action="store_true",
                   help="also require P4 SoftAP and DHCP server readiness in hosted mode")
    p.add_argument("--timer-control", choices=("lowres", "periodic"),
                   help="modify timer boot arguments in the temporary hosted image")
    p.add_argument("--dtc", default="dtc", help="device tree compiler for timer trials")
    args = p.parse_args()
    if args.timer_control and args.mode != "hosted":
        p.error("--timer-control requires --mode hosted")
    if args.require_dhcp and args.mode != "hosted":
        p.error("--require-dhcp requires --mode hosted")
    if sys.platform != "linux" or platform.machine() != "x86_64":
        p.error("Use x86_64 Linux or x86_64 WSL2.")
    if (args.mode == "shell" or args.image) and args.board == "both":
        p.error("Select stamp or tab5 for --mode shell or --image.")
    if args.image and args.mode == "c6":
        p.error("--mode c6 uses only the C6.")
    if (args.c6_image or args.c6_elf) and args.mode not in ("sdio","hosted","c6"):
        p.error("Use --mode sdio, hosted or c6 with C6 files.")
    if args.c6_elf and not args.c6_image:
        p.error("Provide the matching --c6-image.")
    paired = args.mode in ("sdio", "hosted")
    if paired and not shutil.which("node"):
        p.error("Paired emulation requires Node.js (tested on 24).")
    if args.timeout < 1:
        p.error("Use a positive timeout.")
    args.cache.mkdir(parents=True, exist_ok=True)
    args.logs.mkdir(parents=True, exist_ok=True)
    passed = True
    with tempfile.TemporaryDirectory(prefix="p4linux-") as tmp:
        wd = Path(tmp)
        if paired:
            prepare_wasm(wd, args)
        else:
            unpack(asset("emu", args.cache), "esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu", wd/"esp-emu")
            (wd/"esp-emu").chmod(0o700)
        (wd/"settings.json").write_text('{"autoupdate":false}\n')
        if args.mode in ("sdio","hosted","c6"):
            c6 = args.c6_image.read_bytes() if args.c6_image else c6_flash(args.cache)
            print("C6 SHA-256", hashlib.sha256(c6).hexdigest())
            (wd/"c6.bin").write_bytes(c6)
            if args.mode == "c6":
                return 0 if run(None, "c6", wd, None, args) else 1
        unpack(asset("rom", args.cache), "esp32p4_rev0_rom.elf", wd/"rev0.elf")
        (wd/"rev1.3.efuse").write_bytes(EFUSE)
        for board in (["stamp","tab5"] if args.board == "both" else [args.board]):
            if args.image:
                raw = args.image.read_bytes()
                if len(raw) != 16*1024*1024:
                    p.error("Expected full uncompressed 16 MiB P4 flash image.")
            else:
                raw = gzip.decompress(asset(board, args.cache).read_bytes())
                verify(raw, IMAGES[board])
            if args.timer_control:
                raw = emulator_dtb(raw, args.dtc, args.timer_control)
            print(board, "SHA-256", hashlib.sha256(raw).hexdigest())
            for mode in (["stock","check"] if args.mode == "all" else [args.mode]):
                ports = ["ttyGS1", "tty1"] if board == "tab5" else ["ttyGS1"]
                for tty in (ports if mode == "console" else [None]):
                    passed = run(board, mode, wd, raw, args, tty) and passed
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
