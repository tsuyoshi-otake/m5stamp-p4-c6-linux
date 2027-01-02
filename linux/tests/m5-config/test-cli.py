#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare native and legacy reads, then verify the two native exec paths.

Usage: test-cli.py CLI BOARD LEGACY_SCRIPT MENU WRITER (BOARD 0 Stamp, 1 Tab5).
"""
from pathlib import Path
import subprocess
import sys
import tempfile

_, cli, board, script, menu, writer = sys.argv
assert board in ("0", "1")
NATIVE = (Path(cli).resolve(),)
LEGACY = ("/bin/sh", Path(script).resolve())
KEYS = """hostname wifi_mode wifi_ssid wifi_psk wifi_pmf wifi_ap_prefix channel
country wifi_txpower ntp_server debug sdio_mhz ssh_password_auth watchdog
deepsleep auto_reboot autorun autorun_restart lp_core lp_program lp_period
ext5v_en ext_ant_en charger brightness text_color camera password root_password""".split()
BOM = b"\xef\xbb\xbf"
# Invalid as a credential. A reader needs only the nonempty bit.
PRESENT = b"[!]"


def test(root):
    paths = dict(TMP="pub", BOOT_MNT="mnt", ETC_BOARD="defaults", RUN_DIR="run",
                 HOME_M5="m5", HOME_ROOT="root", BLDIR="lights", CAM_DRV="camera",
                 SYS_BOARD="sys", RAILS="rails", TEXTCOLOR_LIB="colors", BOOT_IMG="image")
    env = {"M5CFG_" + key: str(root / name) for key, name in paths.items()}
    env.update(LC_ALL="C", PATH="/usr/bin:/bin", M5CFG_MENU=str(Path(menu).resolve()),
               M5CFG_WRITER=str(Path(writer).resolve()), SSH_CONNECTION="test")
    for name in ("pub", "mnt", "defaults", "run", "m5/.ssh", "root/.ssh"):
        (root / name).mkdir(parents=True)
    checks = 0

    def run(program, args, data=b""):
        p = subprocess.run([*program, *args], cwd=root, env=env, input=data,
                           capture_output=True, timeout=5)
        assert PRESENT not in p.stdout + p.stderr, ("unmasked value", args)
        return p.returncode, p.stdout, p.stderr

    def compare(*args):
        nonlocal checks
        expected = run(LEGACY, args)
        actual = run(NATIVE, args)
        assert actual == expected, (args, expected, actual)
        checks += 1
        return actual

    compare("list")
    compare("get", *KEYS)
    for name in ("authorized_keys", "root_authorized_keys"):
        compare("get", name)
        assert compare("get", "hostname", name)[0] == 64
    assert compare("get", "country", "unknown-key")[0] == 64
    for name in ("unknown-key", "device_id", "ssid", "psk", "maxcpus"):
        assert compare("get", name)[0] == 1
    code, _, usage = compare("get")
    assert code == 64 and (b"restore-c6" in usage) == (board == "1")

    defaults, mounted, pub = (root / name for name in ("defaults", "mnt", "pub"))
    (defaults / "config.txt").write_bytes(b"hostname=builtin\n")
    (defaults / "wpa_supplicant.conf").write_bytes(b' network={\n ssid="built in"\n mode=2\n}')
    (defaults / "wifi-txpower").write_bytes(b"  11 \t\n")
    compare("get", "hostname", "wifi_ssid", "wifi_mode", "wifi_ap_prefix", "wifi_txpower")
    (mounted / "config.txt").write_bytes(b"hostname=mounted\ncountry=JP\n")
    (mounted / "wpa_supplicant.conf").write_bytes(b'ssid=""\nssid="ignored"\nmode=2\r\n')
    compare("get", *KEYS)
    compare("list")

    # Per-file precedence, first definition wins, BOM only at the start,
    # empty values, a line across a read boundary and an unterminated EOF.
    cfg = pub / "config.txt"
    cfg.write_bytes(BOM + b"\thostname \t= native \t\r\nhostname=shadow\n" +
                    b"#" + b"x" * 970 + b"\n  # channel=1\r\nchannel=13\r\n" +
                    BOM + b"country=ignored\nco untry=ignored\n" +
                    b"wifi_mode=\nwifi_ssid=  \r\nwifi_ssid=shadow\n" +
                    b"wifi_psk = " + PRESENT + b"\r\nroot_password = " + PRESENT + b"\n" +
                    b"ext5v_en=1\nbrightness=80\ntext_color=green\ncamera=off\n" +
                    b"lp_core=sleep\nlp_period=1s\nlp_program = name * = ? \t")
    (mounted / "credentials.txt").write_bytes(BOM + b" password = " + PRESENT +
                                             b"\r\ncountry=ignored\nroot_password=\n")
    (pub / "wpa_supplicant.conf").write_bytes(
        b'network={\n\tssid = "Guest Room"\r\nssid="shadow"\n  mode=2 # ap\n}')
    (root / "m5/.ssh/authorized_keys").write_bytes(b"line one\n\nline two")
    (root / "root/.ssh/authorized_keys").touch()
    compare("list")
    for name in (*KEYS, "authorized_keys", "root_authorized_keys"):
        compare("get", name)
    compare("get", *reversed(KEYS), *KEYS)
    compare("get", "wifi_txpower", "wifi_txpower")
    for name in ("sys/lp_core", "lights/panel", "camera"):
        (root / name).mkdir(parents=True)
    for name in ("lights/panel/brightness", "colors", "rails"):
        (root / name).touch()
    (root / "rails").chmod(0o700)
    assert b"brightness = 80\n" in compare("list")[1]
    (pub / "credentials.txt").write_bytes(b"root_password=" + PRESENT)
    compare("get", "root_password", "password", "wifi_psk", "password")
    compare("list")

    # An oversized comment can be streamed. An oversized requested value
    # must fail the entire command before the first value is printed.
    keep = cfg.read_bytes()
    cfg.write_bytes(b"#" + b"x" * 5000 + b"\nhostname=after-comment\n")
    assert run(NATIVE, ("get", "hostname")) == (0, b"after-comment\n", b"")
    cfg.write_bytes(b"hostname=first\nwifi_ssid=" + b"x" * 5000)
    assert run(NATIVE, ("get", "hostname", "wifi_ssid"))[:2] == (1, b"")
    cfg.write_bytes(keep)
    for verb in ("check-c6", "restore-c6"):
        status, out, err = run(NATIVE, (verb, "/missing"))
        assert status == (1 if board == "1" else 64)
        if board == "1":
            assert b"local console" in err
    # A non-PTY Dropbear command can arrive without SSH_* in the environment.
    env.pop("SSH_CONNECTION")
    if board == "1":
        assert b"local console" in run(NATIVE, ("check-c6", "/missing"))[2]
        assert b"Recovery (experimental)" not in run(NATIVE, ("menu",), b"0\n")[1]

    (root / "run/.boot-nosave").write_text("host test\n")
    before = cfg.read_bytes()
    for args in ((), ("menu",)):
        code, out, err = run(NATIVE, args, b"0\n")
        assert code == 0 and b"== m5-config ==" in out and b"host test" in out, (code, err)
    code, out, err = run(NATIVE, ("set", "hostname", "-"), b"new-name\n")
    assert code == 2 and b"not saved: host test" in err, (code, out, err)
    assert run(NATIVE, ("set", "hostname", "-"), b"-bad\n")[0] == 1
    assert run(NATIVE, ("set", "hostname", "-"))[0] == 64
    assert cfg.read_bytes() == before and not (root / "image").exists()
    print(f"PASS: board {board}, {checks} legacy CLI comparisons, menu and writer dispatch")


with tempfile.TemporaryDirectory() as tmp:
    test(Path(tmp))
