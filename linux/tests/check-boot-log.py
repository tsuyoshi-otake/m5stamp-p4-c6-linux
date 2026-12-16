#!/usr/bin/env python3
"""Check a captured serial boot log for the smoke-test markers (#28).

Capture the console with capture-boot.ps1 (it opens the port without
resetting the board), then run:

    python3 linux/tests/check-boot-log.py boot.bin
    python3 linux/tests/check-boot-log.py --after-reboot boot-after-reboot.bin
    python3 linux/tests/check-boot-log.py --expect-cpus 2 --expect-kernel-build "#1 SMP ..." boot.bin
    python3 linux/tests/check-boot-log.py --expect-cpus 2 --cpu-online 0-1 --expect-ap-dhcp ap.bin

Use one boot per capture. For a quiet kernel supply the literal contents of
/sys/devices/system/cpu/online read during that boot, never the expected value.
Use --expect-ap-dhcp when the board is the DHCP server, not for a station.

--after-reboot is for the capture that follows a plain `reboot`; that boot
must not report a crash capsule (#19).  --expect-kernel-build fails unless
the capture's `Linux version` line contains the given string, so the booted
kernel can be checked against the build the flasher reported (tab5 #19).
Prints one PASS/FAIL line per check and exits non-zero when any check fails.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# Lines that must appear: SSH (inetd) came up and the C6 produced wlan0.
REQUIRED = {
    "ssh started": re.compile(r"ES_HOSTKEY INETD_(START|ALREADY)"),
    "wlan0 appeared": re.compile(r"M3-lab: wlan0 appeared"),
    "network up": re.compile(
        r"M3-lab: (SoftAP started|association complete)"),
}

# Lines that must not appear in any boot.
FORBIDDEN = {
    "init marker failure": re.compile(r"\bES_[A-Z_]+ [A-Z_]*FAIL\b"),
    "missing applet": re.compile(r"applet not found"),
    "missing command": re.compile(r"can't execute|: not found$"),
    "kernel oops": re.compile(r"Kernel panic|\bOops\b|\bBUG:"),
    "C6 firmware mismatch": re.compile(
        r"Incompatible ESP Host-firmware release detected"),
    "wlan0 missing": re.compile(r"M3-lab: wlan0 did not (appear|associate)"),
    "DHCP failure": re.compile(r"M3-lab: DHCP failed"),
    "wpa_supplicant failure": re.compile(r"M3-lab: wpa_supplicant (fallback )?failed"),
    # #22: the AP block now verifies the ssid is really reported by iw and
    # that the SDIO link stayed clean; a failed check is a failed boot.
    "SoftAP failure": re.compile(r"M3-lab: SoftAP FAILED"),
    # #5: CPU1 must read back CPU0's PMA/PMP (SMP boot-shim only).
    "CPU1 startup failure": re.compile(r"\bCPU1: failed to (?:come online|start)\b"),
    "CPU1 protection mismatch": re.compile(r"C68 CPU1 PMA/PMP diff=(?!0{8}\b)"),
}

# Reported but not failing: they depend on the config.txt under test.
WARN = {
    "config error": re.compile(r"M3-lab: CONFIG ERROR"),
}

CRASH_CAPSULE = re.compile(r"CRASH_CAPSULE VALID")
KERNEL_TIME = re.compile(r"^\[\s*(\d+\.\d+)\]")
# #5: a boot-shim that parks CPU1 must also report CPU1's PMA/PMP copy.
CPU1_WAITING = re.compile(r"C68 CPU1 WAITING")
CPU1_PROT = re.compile(r"C68 CPU1 PMA/PMP diff=")


CPU_COUNT = re.compile(r"\bBrought up\s+\d+\s+nodes?,\s+(\d+)\s+CPUs?\b")
STATUS = re.compile(r"(?:\[status\] Runtime status updated:\s+|"
                    r"M3-lab: SoftAP DHCP (?:recovered|remains unavailable); |^\s*)status=(\w+)\b")


def check_cpus(lines: list[str], expected: int, online: str | None) -> tuple[bool, str]:
    # CPU1 WAITING is the shim handing off, not proof that Linux brought it up.
    counts = {int(m[1]) for line in lines if (m := CPU_COUNT.search(line))}
    if len(counts) > 1:
        return False, "conflicting boot CPU counts"
    count = next(iter(counts), None)
    evidence = []
    if count is not None:
        evidence.append(f"boot={count}")
    if online is not None:
        # Exactly the sets possible on the P4, with CPU0 as the boot CPU.
        live = {"0": 1, "0-1": 2, "0,1": 2}.get(online.strip())
        if live is None:
            return False, "invalid CPU online list"
        if count is not None and live != count:
            return False, f"conflicting CPU evidence: boot={count} online={online}"
        count = live
        evidence.append(f"online={online}")
    if count is None:
        return False, "no CPU count evidence for this boot"
    return count == expected, f"expected {expected} CPUs: " + ", ".join(evidence)


def check_ap_dhcp(lines: list[str]) -> tuple[bool, str]:
    started = False
    state = None
    for line in lines:
        if "M3-lab: SoftAP started" in line:
            started = True
            state = None
        elif "M3-lab: association complete" in line:
            started = False
            state = None
        elif started and (m := STATUS.search(line)):
            state = m[1]
    return state == "AP_ACTIVE", f"final SoftAP DHCP status: {state or 'missing'}"


def read_lines(path: Path) -> list[str]:
    text = path.read_bytes().decode("utf-8", errors="replace")
    return [line.rstrip("\r") for line in text.split("\n")]


def check(lines: list[str], after_reboot: bool,
          expect_kernel_build: str | None = None, *, expect_cpus: int | None = None,
          cpu_online: str | None = None,
          expect_ap_dhcp: bool = False) -> list[tuple[bool, str]]:
    results: list[tuple[bool, str]] = []

    for name, pattern in REQUIRED.items():
        hit = next((line for line in lines if pattern.search(line)), None)
        results.append((hit is not None, f"{name}" + (f": {hit.strip()}" if hit else "")))

    for name, pattern in FORBIDDEN.items():
        hits = [line.strip() for line in lines if pattern.search(line)]
        results.append((not hits, f"no {name}" + (f": {hits[0]}" if hits else "")))

    if any(CPU1_WAITING.search(line) for line in lines):
        hit = next((line for line in lines if CPU1_PROT.search(line)), None)
        results.append((hit is not None,
                        "CPU1 protection reported" + (f": {hit.strip()}" if hit else "")))

    if expect_cpus is not None or expect_ap_dhcp:
        # A previous success must not satisfy the next boot's requirements.
        # Deep Sleep may start the ROM twice: the first boot only runs the
        # shim to enter sleep; the second is the sole handoff to Linux.
        seen = set()
        multiple = False
        for line in lines:
            if "ESP-ROM:esp32p4" in line and seen:
                multiple = True
            for marker in ("Linux version ", "C68 CPU1 WAITING"):
                if marker in line:
                    multiple |= marker in seen
                    seen.add(marker)
            if CPU_COUNT.search(line) or any(p.search(line) for p in REQUIRED.values()):
                seen.add("kernel evidence")
        results.append((not multiple, "one boot per capture"))
    if expect_cpus is not None:
        results.append(check_cpus(lines, expect_cpus, cpu_online))
    if expect_ap_dhcp:
        results.append(check_ap_dhcp(lines))

    if after_reboot:
        hits = [line.strip() for line in lines if CRASH_CAPSULE.search(line)]
        results.append((not hits,
                        "no crash capsule after reboot"
                        + (f": {hits[0][:120]}" if hits else "")))

    if expect_kernel_build is not None:
        hit = next((line for line in lines if "Linux version " in line), None)
        ok = hit is not None and expect_kernel_build in hit
        results.append((ok, "expected kernel build"
                        + (f": {hit.strip()}" if hit
                           else ": no Linux version line in capture")))
    return results


def ssh_ready_seconds(lines: list[str]) -> float | None:
    """Last kernel timestamp before inetd started; init output has none."""
    last = None
    for line in lines:
        match = KERNEL_TIME.match(line)
        if match:
            last = float(match.group(1))
        if REQUIRED["ssh started"].search(line):
            return last
    return None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("capture", type=Path)
    parser.add_argument("--after-reboot", action="store_true",
                        help="the capture follows a plain reboot; fail on a crash capsule")
    parser.add_argument("--expect-kernel-build", metavar="STRING",
                        help="fail unless the capture's Linux version line contains STRING")
    parser.add_argument("--expect-cpus", type=int, choices=(1, 2),
                        help="require the actual online CPU count")
    parser.add_argument("--cpu-online", metavar="LIST",
                        help="same-boot /sys/devices/system/cpu/online contents")
    parser.add_argument("--expect-ap-dhcp", action="store_true",
                        help="require the last SoftAP status to be AP_ACTIVE")
    args = parser.parse_args(argv)
    if args.cpu_online is not None and args.expect_cpus is None:
        parser.error("--cpu-online requires --expect-cpus")

    lines = read_lines(args.capture)
    results = check(lines, args.after_reboot, args.expect_kernel_build,
                    expect_cpus=args.expect_cpus, cpu_online=args.cpu_online,
                    expect_ap_dhcp=args.expect_ap_dhcp)
    if args.expect_cpus is None:
        print("INFO: CPU count not checked (use --expect-cpus)")
    for ok, message in results:
        print(f"{'PASS' if ok else 'FAIL'}: {message}")
    for name, pattern in WARN.items():
        for line in lines:
            if pattern.search(line):
                print(f"WARN: {name}: {line.strip()}")
    ready = ssh_ready_seconds(lines)
    if ready is not None:
        print(f"INFO: SSH started after kernel time {ready:.1f} s or later")
    return 0 if all(ok for ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())
