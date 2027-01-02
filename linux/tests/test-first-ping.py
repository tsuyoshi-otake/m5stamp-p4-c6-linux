#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the actual inotify/exec/reap paths with synthetic leases and pings."""
from pathlib import Path
import subprocess as sp
import tempfile

src = Path(__file__).resolve().parents[1] / "tools/profile-first-ping"
lease = "status=CONNECTED\nwifi_mode=sta\ngateway=192.168.4.1\nssid=PRIVATE\n"
route = "wlan0 00000000 0104A8C0 0003 0 0 0 00000000 0 0 0\n"


def trial(codes, *, new_lease=lease, default=route, status=0, check_c6=False):
    (root/"run/status.txt").write_text("status=CONNECTING\nwifi_mode=sta\n")
    (root/"proc/net/route").write_text("eth0 " + route[6:] + default)
    (root/"proc/net/arp").write_text("192.168.4.1 0x1 0x0 11:22 * wlan0\n")
    (root/"proc/net/snmp").write_text("Icmp: InMsgs OutEchos OutDestUnreachs\nIcmp: 9 0 0\n")
    (root/"proc/esp32_sdio_h2c_obs").write_text("status=ok\nraw_hex=PRIVATE\n")
    (root/"codes").write_text(codes)
    (root/"count").write_text("0\n")
    with sp.Popen([root/"probe", *(["--cmd52"] if check_c6 else [])], cwd=root,
                  stdout=sp.PIPE, stderr=sp.PIPE, text=True) as p:
        assert p.stdout.readline().startswith("armed_ms=")
        staged = root/"run/.tmp"
        staged.write_text(new_lease)
        staged.replace(root/"run/status.txt")
        out, err = p.communicate(timeout=4)
        assert not err and p.returncode == status, (out, err)
        assert all(secret not in out for secret in ("PRIVATE", "192.168.", "11:22", "0104A8C0"))
    return out


with tempfile.TemporaryDirectory() as w:
    root = Path(w)
    for name in ("run", "proc/net", "bin"):
        (root/name).mkdir(parents=True)
    # This is the only ping executable available to the compiled probe.
    stub = root/"bin/ping"
    stub.write_text("""#!/bin/sh
[ "$#" -eq 1 ] && [ "$1" = 192.168.4.1 ] || exit 99
echo PRIVATE >&2
echo PRIVATE
read -r count < count
read -r codes < codes
rest=${codes#?}
rc=${codes%"$rest"}
echo "$rest" >codes
if [ "$rc" = 9 ]; then exit 1; fi
count=$((count + 1))
echo "$count" >count
echo "Icmp: InMsgs OutEchos OutDestUnreachs" >proc/net/snmp
echo "Icmp: 10 $count 0" >>proc/net/snmp
echo "192.168.4.1 0x1 0x2 11:22 * wlan0" >proc/net/arp
if [ "$rc" = 8 ]; then echo "status=DISCONNECTED" >run/status.txt; exit 1; fi
exit "$rc"
""")
    stub.chmod(0o755)
    sp.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-DGAP_MS=1",
            f'-DROOT="{root}"', src/"first-ping.c", "-o", root/"probe"], check=True)
    out = trial("00000", check_c6=True)
    assert "route=1 arp=1" in out and "arp_pre=1 arp_post=2 route_post=1 cmd52=1" in out
    assert out.count("rc=0 echo_delta=1") == 5 and "nonreply=0 max_run=0 uncertain=0" in out
    stale = sp.run([root/"probe"], capture_output=True, text=True)
    assert stale.returncode == 2 and stale.stdout == "already_connected\n"
    out = trial("10000", status=1)
    assert "nonreply=1 max_run=1 uncertain=0" in out and "first_reply_ms=-1" not in out
    assert "cmd52=-1" in out
    assert "nonreply=3 max_run=2" in trial("11010", status=1)
    assert "first_reply_ms=-1 nonreply=5 max_run=5" in trial("11111", status=1)
    assert "nonreply=0 max_run=0 uncertain=1" in trial("90000", status=2)
    assert "lease_or_route_missing" in trial("80000", status=2)
    assert "unexpected_gateway" in trial("", new_lease=lease.replace("4.1", "4.2"), status=2)
    assert "lease_or_route_missing" in trial("", default=route.replace("0003", "0001"), status=2)
    assert "lease_or_route_missing" in trial("", default="", status=2)
    assert (root/"count").read_text().strip() == "0"
print("PASS first ping, route and gateway scope, delayed join, loss runs, disconnect and redaction")
