#!/usr/bin/env python3
"""Self-test for check-boot-log.py with synthetic captures."""

import importlib.util
import io
import tempfile
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("check_boot_log", HERE / "check-boot-log.py")
cbl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cbl)

GOOD = b"""boot: CRASH_CAPSULE empty/invalid\r
[    0.000000] Linux version 6.18.35 (builder@x) #1 SMP\r
[    9.120000] esp32_sdio: loading out-of-tree module taints kernel.\r
M3-lab: wlan0 appeared\r
M3-lab: starting SoftAP mode from /tmp/wpa_supplicant.conf\r
M3-lab: SoftAP started (SSID: m5-ab12, IP: 192.168.4.1)\r
[   14.500000] random: crng init done\r
ES_HOSTKEY GEN_BEGIN\r
ES_HOSTKEY GEN_OK\r
ES_HOSTKEY NONEMPTY_OK\r
ES_HOSTKEY INETD_START\r
"""


def run(data: bytes, *args: str) -> tuple[int, str]:
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "boot.bin"
        path.write_bytes(data)
        out = io.StringIO()
        with redirect_stdout(out):
            rc = cbl.main([*args, str(path)])
    return rc, out.getvalue()


def expect(cond: bool, what: str) -> None:
    if not cond:
        raise SystemExit(f"FAIL: {what}")


rc, out = run(GOOD)
expect(rc == 0 and "FAIL" not in out, f"good boot passes\n{out}")
expect("kernel time 14.5 s" in out, f"SSH ready time is reported\n{out}")

rc, out = run(GOOD, "--after-reboot")
expect(rc == 0, f"empty capsule passes after reboot\n{out}")

rc, out = run(GOOD.replace(b"GEN_OK", b"GEN_FAIL"))
expect(rc == 1 and "FAIL: no init marker failure: ES_HOSTKEY GEN_FAIL" in out,
       f"GEN_FAIL is caught\n{out}")

rc, out = run(GOOD + b"sh: pidof: applet not found\r\n")
expect(rc == 1 and "missing applet" in out, f"missing applet is caught\n{out}")

# #22: an AP that never went on air must fail the check even when the
# boot script had printed "SoftAP started" for it in an older image.
rc, out = run(GOOD + b"M3-lab: SoftAP FAILED: no ssid in iw dev wlan0 info; beacons never went out\r\n")
expect(rc == 1 and "FAIL: no SoftAP failure" in out,
       f"SoftAP FAILED is caught\n{out}")

rc, out = run(GOOD.replace(b"ES_HOSTKEY INETD_START\r\n", b""))
expect(rc == 1 and "FAIL: ssh started" in out, f"missing SSH start is caught\n{out}")

capsule = GOOD.replace(b"CRASH_CAPSULE empty/invalid",
                       b"CRASH_CAPSULE VALID seq=3 reason=1 captured_cpu=0")
rc, _ = run(capsule)
expect(rc == 0, "a capsule alone does not fail a cold boot")
rc, out = run(capsule, "--after-reboot")
expect(rc == 1 and "FAIL: no crash capsule after reboot" in out,
       f"capsule after reboot is caught\n{out}")

prot = b"boot: C68 CPU1 PMA/PMP diff=%s\r\n"
rc, out = run(prot % b"00000000" + GOOD)
expect(rc == 0, f"CPU1 with CPU0's PMA/PMP passes\n{out}")
rc, out = run(prot % b"20000000" + GOOD)
expect(rc == 1 and "FAIL: no CPU1 protection mismatch" in out,
       f"a CPU1 PMA/PMP mismatch is caught\n{out}")
waiting = b"I (3163) boot: C68 CPU1 WAITING; CPU0 -> Linux\r\n"
rc, out = run(prot % b"00000000" + waiting + GOOD)
expect(rc == 0 and "PASS: CPU1 protection reported" in out,
       f"a parked CPU1 with its PMA/PMP line passes\n{out}")
rc, out = run(waiting + GOOD)
expect(rc == 1 and "FAIL: CPU1 protection reported" in out,
       f"a parked CPU1 without the PMA/PMP line is caught\n{out}")

rc, out = run(GOOD + b"M3-lab: CONFIG ERROR: country=xx1 is not a two-letter code; ignored\r\n")
expect(rc == 0 and "WARN: config error" in out, f"config errors only warn\n{out}")

rc, out = run(GOOD, "--expect-kernel-build", "#1 SMP")
expect(rc == 0 and "PASS: expected kernel build" in out,
       f"a matching kernel build passes\n{out}")

rc, out = run(GOOD, "--expect-kernel-build", "#2 SMP")
expect(rc == 1 and "FAIL: expected kernel build" in out,
       f"a different kernel build is caught\n{out}")

rc, out = run(GOOD.replace(b"Linux version", b"Kernel release"), "--expect-kernel-build", "#1 SMP")
expect(rc == 1 and "FAIL: expected kernel build" in out,
       f"a capture without a Linux version line is caught\n{out}")

two = b"smp: Brought up 1 node, 2 CPUs\r\n"
one = b"Brought up 1 node, 1 CPU\n"
smp = ("--expect-cpus", "2")
for snippet, args, want in (
    (two, smp, 0),
    (b"Brought up 2 nodes, 2 CPUs\n", smp, 0),
    (one, smp, 1),
    (one, ("--expect-cpus", "1"), 0),
    (two + one, smp, 1),
    (b"", smp, 1),
    (b"", (*smp, "--cpu-online", "0-1"), 0),
    (two, (*smp, "--cpu-online", "0,1"), 0),
    (two, (*smp, "--cpu-online", "0"), 1),
    (two, (*smp, "--cpu-online", "1-0"), 1),
    (two + GOOD, smp, 1),
    (two + b"CPU1: failed to come online\n", smp, 1),
    (b"CPU1: failed to start\n", (), 1),
    (two + prot % b"00000001", smp, 1),
):
    rc, out = run(GOOD + snippet, *args)
    expect(rc == want, f"CPU check {args} {snippet!r}\n{out}")
expect("CPU count not checked" in run(GOOD)[1], "legacy smoke test reports its scope")

rom = b"ESP-ROM:esp32p4-eco2-20240710\n"
rc, out = run(rom + b"boot: DEEP_SLEEP seq=1\n" + rom + GOOD + two, *smp)
expect(rc == 0, f"sleep entry has no Linux handoff before the wake\n{out}")
rc, out = run(GOOD + rom + two, *smp)
expect(rc == 1, f"only the previous boot had userspace markers\n{out}")

failed = b"[status] Runtime status updated: status=AP_DHCP_FAILED ip=192.168.4.1\n"
up = b"[status] Runtime status updated: status=AP_ACTIVE ip=192.168.4.1\n"
for tail, want in ((b"", 1), (failed, 1), (failed + up, 0), (up + failed, 1),
                   (up + b"M3-lab: SoftAP started\n", 1),
                   (up + b"M3-lab: association complete\n", 1),
                   (up + GOOD, 1), (b"status=AP_ACTIVE\n", 0)):
    rc, out = run(GOOD + tail, "--expect-ap-dhcp")
    expect(rc == want, f"AP status {tail!r}\n{out}")

print("PASS: check-boot-log flags failures and passes a clean boot")
