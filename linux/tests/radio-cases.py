#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise production regulatory and TX power handlers in an isolated root."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
BOARD = HERE.parent / "m3-lab/rootfs-overlay-tab5/etc/board/wifi-txpower"
MAIN = """
#include "net.h"

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "start")) {
        select_conf();
        return apply_country(0);
    }
    txpower_apply(argv[1]);
    return 0;
}
"""
IW = r"""#!/bin/sh
set -eu
echo "$*" >> calls
case "$*" in
    'reg get')
        if test -f large; then
            i=0
            while test "$i" -lt 200; do echo 'some fairly long header line'; i=$((i+1)); done
        fi
        echo global
        echo "country $(cat region): DFS-UNSET"
        echo 'phy#0'
        echo 'country AU: DFS-UNSET'
        if test -f delayed; then mv delayed region; fi ;;
    'reg reload') : ;;
    'reg set '*)
        test ! -f reject-region || exit 1
        if test -f delay; then echo "$3" > delayed
        elif test ! -f ignore-region; then echo "$3" > region; fi ;;
    'dev wlan0 set txpower limit '*)
        test ! -f reject || exit 1
        echo "$(($6 / 100))" > power ;;
    'dev wlan0 set txpower auto')
        test ! -f reject || exit 1
        echo auto > power ;;
    'dev wlan0 info')
        value=$(cat power)
        if test -f mismatch; then value=18; fi
        printf 'Interface wlan0\n\ttype managed\n\ttxpower %s.00 dBm\n' "$value" ;;
    *) exit 77 ;;
esac
"""
HELPER = """#!/bin/sh
echo "helper $*" >> calls
case "$(cat result)" in
    fail) exit 1 ;;
    replace) echo 37 > sys/class/net/wlan0/ifindex ;;
    down) echo dormant > sys/class/net/wlan0/operstate ;;
esac
"""


class Radio(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name).resolve()
        (cls.root / "radio-main.c").write_text(MAIN)
        for program in cls.programs:
            subprocess.run(["sh", HERE / "network-host.sh", cls.root, program], check=True)

    def setUp(self):
        for directory in ["boot", "tmp", "etc", "run", "sys", "usr"]:
            shutil.rmtree(self.root / directory, ignore_errors=True)
        for directory in ["boot", "tmp", "etc/board", "run", "sys/class/net/wlan0",
                          "usr/lib/board", "usr/sbin"]:
            (self.root / directory).mkdir(parents=True)
        for name in ["delay", "delayed", "reject", "reject-region", "ignore-region",
                     "mismatch", "large"]:
            (self.root / name).unlink(missing_ok=True)
        self.iw = self.root / "usr/sbin/iw"
        self.iw.write_text(IW)
        self.iw.chmod(0o755)
        self.calls = self.root / "calls"
        self.calls.write_text("")
        self.region = self.root / "region"
        self.region.write_text("JP")
        self.power = self.root / "power"
        self.power.write_text("auto")
        self.cfg = self.root / "boot/config.txt"
        self.board = self.root / "etc/board/wifi-txpower"
        self.state = self.root / "sys/class/net/wlan0/operstate"
        self.state.write_text("up\n")
        self.index = self.state.with_name("ifindex")
        self.index.write_text("21\n")
        self.limit = self.root / "run/wifi-txpower"
        self.done = self.limit.with_suffix(".done")
        self.undo = self.limit.with_suffix(".auto")
        self.pre = self.limit.with_suffix(".pre")

    def invoke(self, *args):
        proc = subprocess.run([self.root / args[0], *args[1:]], cwd=self.root,
                              text=True, capture_output=True, timeout=10)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        return proc.stdout + proc.stderr

    def tx(self, phase="live"):
        return self.invoke("radio", phase)

    def power_calls(self):
        return [c.split()[-1] for c in self.calls.read_text().splitlines()
                if c.startswith("dev wlan0 set txpower ")]

    def released(self):
        self.assertEqual(self.power.read_text().strip(), "auto")
        self.assertEqual(self.limit.read_text(), "")
        for file in [self.done, self.pre, self.undo]:
            self.assertFalse(file.exists(), file)


class Country(Radio):
    programs = ("radio", "network")

    def apply(self, *keys):
        self.invoke("network", "apply", *keys)
        if "country" in keys:
            generation = (self.root / "run/.netapply.done").read_text().strip()
            record = self.record()
            self.assertEqual(record["generation"], generation)
            return record

    def record(self):
        result = (self.root / "run/.netapply.country").read_text()
        return dict(line.split("=", 1) for line in result.splitlines())

    def capped(self):
        self.cfg.write_text("country=JP\nwifi_txpower=13\n")
        self.apply("country", "wifi_txpower")
        self.assertEqual(self.power.read_text().strip(), "13")
        self.assertEqual(self.done.read_text(), "21 13\n")
        self.calls.write_text("")

    def test_order_and_auto(self):
        self.cfg.write_text("wifi_txpower=auto\n")
        self.apply("country")
        self.assertEqual(self.power_calls(), [])
        for region in ["US", "JP"]:
            for keys in [("country", "wifi_txpower"), ("wifi_txpower", "country")]:
                self.capped()
                self.cfg.write_text(f"country={region}\nwifi_txpower=auto\n")
                result = self.apply(*keys)
                self.assertEqual(result["applied"], region)
                self.assertEqual(result["state"], "applied")
                self.apply("wifi_txpower")
                self.assertEqual(self.power_calls(), ["auto"])
                self.released()

    def test_removing_both_keys(self):
        self.capped()
        self.cfg.write_text("")
        self.assertEqual(self.apply("country", "wifi_txpower")["applied"], "00")
        self.released()
        self.board.write_text("11\n")
        self.capped()
        self.cfg.write_text("")
        self.assertEqual(self.apply("wifi_txpower", "country")["applied"], "00")
        self.assertEqual(self.power_calls(), ["1100"])
        self.assertEqual(self.done.read_text(), "21 11\n")

    def test_failed_auto_retries_using_the_same_config(self):
        self.capped()
        self.cfg.write_text("country=US\nwifi_txpower=auto\n")
        (self.root / "tmp/config.txt").write_text("wifi_txpower=15\n")
        reject = self.root / "reject"
        reject.touch()
        self.apply("country", "wifi_txpower")
        self.assertEqual(self.power_calls(), ["auto"])
        self.assertTrue(self.undo.exists())
        self.assertEqual(self.power.read_text().strip(), "13")
        reject.unlink()
        self.apply("wifi_txpower")
        self.apply("wifi_txpower")
        self.assertEqual(self.power_calls(), ["auto", "auto"])
        self.released()

    def test_deferred_undo(self):
        self.state.write_text("dormant")
        self.cfg.write_text("wifi_txpower=13")
        self.tx("pre")
        self.cfg.write_text("country=JP\nwifi_txpower=auto")
        self.apply("country", "wifi_txpower")
        self.assertEqual(self.power_calls(), ["1300"])
        self.assertTrue(self.undo.exists())
        self.state.write_text("up")
        self.apply("wifi_txpower")
        self.released()

    def test_reapply_on_existing_interface(self):
        for state in ["dormant", "up"]:
            self.capped()
            self.cfg.write_text("country=US\nwifi_txpower=13\n")
            self.state.write_text(state)
            reject = self.root / "reject"
            if state == "up":
                reject.touch()
            self.apply("country")
            self.assertEqual(self.done.read_text(), "- 13\n")
            self.assertEqual(self.limit.read_text(), "13\n")
            reject.unlink(missing_ok=True)
            self.state.write_text("up")
            self.calls.write_text("")
            self.apply("wifi_txpower")
            self.assertEqual(self.power_calls(), ["1300"])
            self.assertEqual(self.done.read_text(), "21 13\n")

    def test_matching_and_bounded_readback(self):
        self.cfg.write_text("\ufeff  country = j p\r\ncountry=US")
        self.assertEqual(self.apply("country")["applied"], "JP")
        self.assertEqual(self.calls.read_text().strip(), "reg get")
        (self.root / "delay").touch()
        self.cfg.write_text("country=ca")
        self.assertEqual(self.apply("country")["applied"], "CA")
        self.assertEqual(self.calls.read_text().count("reg get"), 4)
        (self.root / "delay").unlink()
        (self.root / "ignore-region").touch()
        self.cfg.write_text("country=AU")
        self.calls.write_text("")
        result = self.apply("country")
        self.assertEqual(result["state"], "restart-required")
        self.assertEqual(result["applied"], "CA")
        self.assertEqual(self.calls.read_text().count("reg get"), 4)
        self.state.write_text("dormant")
        self.assertEqual(self.apply("country")["state"], "failed")
        (self.root / "reject-region").touch()
        result = self.apply("country")
        self.assertEqual((result["state"], result["applied"]), ("failed", "unknown"))

    def test_wpa_selection(self):
        self.cfg.write_text("country=JPN")
        self.assertEqual(self.apply("country")["requested"], "invalid")
        self.assertEqual(self.calls.read_text(), "")
        self.cfg.unlink()
        self.cfg.mkdir()
        self.assertEqual(self.apply("country")["requested"], "unreadable")
        self.cfg.rmdir()
        (self.root / "tmp/wpa_supplicant.conf").write_text("country=US")
        self.assertEqual(self.apply("country")["requested"], "US")
        self.cfg.write_text("wifi_ssid=example")
        self.invoke("radio", "start")
        self.assertEqual(self.record()["applied"], "00")
        self.cfg.write_text("")
        current = self.root / "run/selected"
        (self.root / "run/.es-wpa-conf").write_text(str(current) + "\n")
        self.assertEqual(self.apply("country")["requested"], "00")
        current.mkdir()
        self.assertEqual(self.apply("country")["requested"], "unreadable")
        current.rmdir()
        current.write_text("country=?")
        self.assertEqual(self.apply("country")["requested"], "invalid")
        current.write_text("country=fr")
        self.assertEqual(self.apply("country")["applied"], "FR")
        self.cfg.write_text("country=de")
        self.assertEqual(self.apply("country")["applied"], "DE")

    def test_long_global_output(self):
        (self.root / "large").touch()
        (self.root / "run/.netapply.done").write_text("2147483647\n")
        self.cfg.write_text("country=JP")
        self.assertEqual(self.apply("country")["applied"], "JP")
        self.assertEqual(self.calls.read_text(), "reg get\n")


class Power(Radio):
    programs = ("radio",)

    def test_board_default_and_parser(self):
        self.cfg.write_text("hostname=test")
        self.tx()
        self.assertEqual(self.calls.read_text(), "")
        self.assertEqual(BOARD.read_text().strip(), "11")
        self.board.write_text(BOARD.read_text())
        note = self.tx()
        self.assertIn("Wi-Fi TX power limit 11 dBm (the C6 reports 11 dBm)", note)
        self.assertEqual(self.power_calls(), ["1100"])
        self.assertEqual(self.done.read_text(), "21 11\n")
        self.cfg.write_text("\ufeff\t wifi_txpower \t= \t1 5 \r\nwifi_txpower=8")
        self.tx()
        self.cfg.write_text(" #wifi_txpower=8\nwifi_txpower_extra=20\nwifi_txpower=13")
        self.tx()
        self.assertEqual(self.power_calls(), ["1100", "1500", "1300"])

    def test_values_and_bounds(self):
        self.board.write_text("11")
        for power in range(8, 21):
            self.cfg.write_text(f"wifi_txpower={power}")
            self.tx()
            self.assertEqual(self.power_calls()[-1], str(100 * power))
            self.assertEqual(self.limit.read_text(), f"{power}\n")
        for value in ["7", "21", "abc", "11.5", "08", "11x", "AUTO", "-11", "0"]:
            self.cfg.write_text(f"wifi_txpower={value}")
            self.assertIn(f"wifi_txpower={value} is not 8-20 or auto; using 11", self.tx())
            self.assertEqual(self.power_calls()[-1], "1100")

    def test_auto_and_stale_record(self):
        self.board.write_text("11\n")
        self.cfg.write_text("wifi_txpower=auto")
        self.tx()
        self.assertEqual(self.calls.read_text(), "")
        self.released()
        for record, state in [("21 11", "up"), ("- 11", "dormant")]:
            self.state.write_text(state)
            self.done.write_text(record + "\n")
            self.tx()
            self.released()
        self.assertEqual(self.power_calls(), ["auto", "auto"])

    def test_verify_and_early_failure(self):
        self.cfg.write_text("wifi_txpower=13")
        self.state.write_text("dormant")
        self.tx()
        self.assertEqual(self.calls.read_text(), "")
        self.assertEqual(self.limit.read_text(), "13\n")
        self.tx("up")
        self.assertEqual(self.done.read_text(), "21 13\n")
        self.done.unlink()
        self.state.write_text("up")
        reject = self.root / "reject"
        reject.touch()
        self.assertIn("could not set the Wi-Fi TX power limit (13 dBm)", self.tx())
        self.assertFalse(self.done.exists())
        reject.unlink()
        (self.root / "mismatch").touch()
        self.assertIn("C6 reports 18 dBm", self.tx())
        self.assertEqual(self.done.read_text(), "- 13\n")

    def test_pre_scan_and_auto_retry(self):
        self.board.write_text("11\n")
        self.state.write_text("dormant")
        self.cfg.write_text("wifi_txpower=auto")
        self.done.write_text("21 11\n")
        self.tx("pre")
        self.assertEqual(self.done.read_text(), "21 11\n")
        self.assertEqual(self.calls.read_text(), "")
        self.done.unlink()
        self.cfg.write_text("wifi_txpower=abc")
        reject = self.root / "reject"
        reject.touch()
        self.assertIn("before the scan (11 dBm)", self.tx("pre"))
        self.assertFalse(self.pre.exists())
        reject.unlink()
        self.assertNotIn("CONFIG ERROR", self.tx("pre"))
        self.assertEqual(self.pre.read_text(), "11\n")
        self.assertFalse(self.done.exists())
        self.cfg.write_text("wifi_txpower=auto")
        self.tx()
        self.assertTrue(self.undo.exists())
        self.assertEqual(self.power_calls(), ["1100", "1100"])
        self.state.write_text("up")
        reject.touch()
        self.tx()
        self.assertTrue(self.undo.exists())
        self.assertTrue(self.pre.exists())
        reject.unlink()
        self.tx()
        self.tx()
        self.released()
        self.assertEqual(self.power_calls(), ["1100", "1100", "auto", "auto"])

    def test_native_verification_and_replaced_interface(self):
        helper = self.root / "usr/lib/board/link-txpower"
        helper.write_text(HELPER)
        helper.chmod(0o755)
        result = self.root / "result"
        result.write_text("ok")
        self.state.write_text("dormant")
        self.cfg.write_text("wifi_txpower=13")
        self.tx()
        self.assertEqual(self.calls.read_text(), "")
        self.assertEqual(self.limit.read_text(), "13\n")
        self.state.write_text("up")
        self.tx()
        self.assertEqual(self.done.read_text(), "21 13\n")
        self.assertEqual(self.calls.read_text(), "helper 21 13\n")
        for action in ["fail", "replace", "down"]:
            self.calls.write_text("")
            self.index.write_text("21")
            result.write_text(action)
            self.done.write_text("21 13\n")
            self.tx()
            self.assertEqual(self.done.read_text(), "- 13\n")
            self.assertEqual(self.calls.read_text(), "helper 21 13\n")
        self.state.write_text("up")
        self.cfg.write_text("wifi_txpower=auto")
        self.tx()
        self.released()
        self.assertEqual(self.power_calls(), ["auto"])


if __name__ == "__main__":
    unittest.main()
