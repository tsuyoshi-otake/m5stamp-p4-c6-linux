#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the native settings menu with isolated devices and no drive."""
from pathlib import Path
import subprocess
import sys
import tempfile

MENU = Path(sys.argv[1]).resolve()


def program(file, contents):
    file.write_text("#!/bin/sh\nset -eu\n" + contents)
    file.chmod(0o755)


def run(root):
    for d in ("lp_core", "camera", "battery", "backlight", "home/.ssh"):
        (root / d).mkdir(parents=True)
    fixture = root / "config.txt"
    fixture.write_bytes(b"\xef\xbb\xbf lp_core = sleep\r\nlp_core=off\n\xef\xbb\xbflp_program=ignored\n"
                        b"lp_program= test * = x \r\nlp_period=\nlp_period=5s\n"
                        b"wifi_ssid=\nwifi_ssid=ignored\next5v_en=1\next_ant_en=0\n")
    (root / "wpa_supplicant.conf").write_bytes(b'network={\n ssid="Guest Room"\r\n mode=2\n}\n')
    (root / "default-hostname").touch()
    (root / "status").write_text("ip_address=192.0.2.8\n")
    (root / "battery/capacity").write_text("52\n")
    (root / "battery/status").write_text("Charging\n")
    (root / "home/.ssh/authorized_keys").write_text("synthetic-line\n\nsecond-line")
    (root / "backlight/brightness").write_text("128\n")
    (root / "backlight/max_brightness").write_text("255\n")
    (root / "colors").touch()
    (root / ".boot-nosave").write_text("test refusal\n")
    (root / "trace").touch()
    program(root / "lun", 'test "$1" = state\necho no-drive\n')
    program(root / "sysinfo", "echo test-sysinfo\n")
    program(root / "ble", '''
test "$BLE_KBD_PERSIST" = 0
case "$1" in
  list) echo 'AA:BB:CC:DD:EE:01 type=2' ;;
  scan) exit 1 ;;
  *) echo "unexpected BLE action $1" >> "$TEST_DIR/trace"; exit 1 ;;
esac
''')
    (root / "hold").write_text("AA:BB:CC:DD:EE:01 refused 60\nAA:BB:CC:DD:EE:77 failing 120\n")
    program(root / "writer", '''
printf '%s\\n' "$*" >> "$TEST_DIR/trace"
test "$1" = menu-set && test "$3" = - || exit 64
IFS= read -r value || exit 64
case "$2" in
  wifi_psk) test "$value" = "test-input-only" || exit 64 ;;
  wifi_ssid) test "$value" = "-" || exit 64 ;;
  brightness) test "$value" = 80 || exit 64 ;;
  *) exit 1 ;;
esac
echo writer-ok
''')

    env = dict(PATH="/bin:/usr/bin", TEST_DIR=str(root))
    for name in ("TMP", "RUN_DIR", "ETC_BOARD", "BOOT_MNT", "BLDIR", "SYS_BOARD", "PSUPPLY"):
        env["M5CFG_" + name] = str(root)
    for name, path in dict(HOME_M5="home", HOME_ROOT="empty", USB_LUN="lun", WRITER="writer",
                           RAILS="lun", SYSINFO="sysinfo", CAM_DRV="camera", BLE_KBD="ble",
                           STATUS_TXT="status", BLE_STATUS="hold", TEXTCOLOR_LIB="colors").items():
        env["M5CFG_" + name] = str(root / path)

    def play(script, **extra):
        proc = subprocess.run([MENU, "menu"], input=script, timeout=8, cwd=root, text=True,
                              env={**env, **extra}, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        assert proc.returncode == 0, proc.returncode
        assert "test-input-only" not in proc.stdout + proc.stderr
        return proc.stdout

    out = play("1\n0\n2\n5\n0\n0\n6\n0\n8\n3\n0\n0\n9\n1\n\n0\n0\n")
    for part in ("NOT SAVED this boot", " ap Guest Room 192.0.2.8", " installed: 2 key(s)",
                 "ext5v_en:1  ext_ant_en:0", "camera on/off", " core:sleep  period:\n",
                 " prog:test * = x", " usb:     no-drive", " battery: 52% Charging", "test-sysinfo"):
        assert part in out, part
    out = play("10\n1\n6\nno\n1\nno\n0\n0\n", SSH_CONNECTION="test")
    assert "Recovery (experimental)" not in out and "Stock bundle directory" not in out
    assert out.count("You are on SSH") == 2
    assert "Recovery (experimental)" not in play("0\n", SSH_TTY="/dev/pts/1")
    assert "You are on SSH" in play("1\n1\nno\n0\n0\n", SSH_CLIENT="test")
    out = play("7\n2\n\n1\n\n0\n0\n")
    assert "scan failed" in out and "AA:BB:CC:DD:EE:01: this keyboard" in out
    assert "AA:BB:CC:DD:EE:77" not in out
    assert not (root / "trace").read_bytes()
    out = play("1\n3\ntest-input-only\n\n2\n-\n\n0\n4\n1\n80\n\n0\n0\n")
    assert out.count("writer-ok") == 3
    assert (root / "trace").read_text().splitlines() == [
        "menu-set wifi_psk -", "menu-set wifi_ssid -", "menu-set brightness -"]
    assert (root / "backlight/brightness").read_text().strip() == "204"
    out = play("6\n7\n4\n0\n", M5CFG_RAILS="/missing", M5CFG_BLE_KBD="/missing",
               M5CFG_TEXTCOLOR_LIB="/missing", M5CFG_BLDIR="/missing")
    assert all(s not in out for s in ("Ports", "Bluetooth keyboard", "Display"))
    assert "== Wi-Fi ==" in play("1\n")


with tempfile.TemporaryDirectory() as tmp:
    run(Path(tmp))
print("PASS: native menu, board gates, SSH, device snapshots, writer stdin and EOF")
