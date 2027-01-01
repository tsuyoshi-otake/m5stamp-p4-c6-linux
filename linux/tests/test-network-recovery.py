#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Execute the native dispatcher against a private filesystem.

Replace only the SDIO wait with an exec peer for PID and queue tests.
test-c6-rebind.c separately exercises actual device timing and reset pins.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
WORKER = """#!/bin/sh
set -eu
test "$$" = "$(cat run/.netapply.lock/pid)"
test "$(cat run/.netapply.pending.req.$$.0)" = c6link
test "$(cat run/.netapply.done)" = 7
test ! -e run/.es-wpa-sup && test ! -e run/.es-udhcpd-sup || exit 92
echo "$$ $1" > events
if [ -n "$ARRIVAL" ]; then
    ./network apply "$ARRIVAL"
    test "$$" = "$(cat run/.netapply.lock/pid)"
    test "$(cat run/.netapply.done)" = 7
fi
exec ./network --c6-finish "$RESULT"
"""


class Recovery(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.tmp.name)
        subprocess.run(["sh", HERE / "network-host.sh", cls.root, "network"], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def stub(self, name, text):
        path = self.root / name
        path.write_text(text)
        path.chmod(0o755)
        return path

    def setUp(self):
        for p in self.root.iterdir():
            if p.is_dir():
                shutil.rmtree(p)
            elif p.name != "network":
                p.unlink()
        for name in ("bin", "usr/lib/board", "run", "proc", "etc/board", "sys/class/net",
                     "sys/bus/platform/devices/50083000.mmc", "sys/firmware/devicetree/base",
                     "sys/bus/platform/drivers/dw_mmc/50083000.mmc"):
            (self.root / name).mkdir(parents=True)
        self.run_dir = self.root / "run"
        self.lock = self.run_dir / ".netapply.lock"
        self.done = self.run_dir / ".netapply.done"
        self.done.write_text("7\n")
        self.events = self.root / "events"
        self.obs = self.root / "proc/esp32_sdio_h2c_obs"
        self.obs.write_text("status=no_func\n")
        (self.root / "proc/modules").write_text("esp32_sdio 123 0 - Live 0\n")
        self.driver = self.root / "sys/bus/platform/drivers/dw_mmc"
        for action in ("bind", "unbind"):
            (self.driver / action).touch()
        (self.root / "sys/firmware/devicetree/base/model").write_bytes(b"Stamp-P4\0")
        self.worker = self.stub("usr/lib/board/c6-recover", WORKER)
        self.stub("bin/dmesg", "#!/bin/sh\necho 'print_reset_reason: FIRST'\necho 'print_reset_reason: LAST'\n")

    def invoke(self, *args, result="failed", arrival="", rc=0, setup=""):
        cmd = ["./network", *args]
        if setup:
            cmd = ["sh", "-ec", setup + '\nexec "$@"', "fixture", *cmd]
        with subprocess.Popen(cmd, cwd=self.root, env=dict(os.environ, RESULT=result, ARRIVAL=arrival,
                              ES_SDIO_MHZ="5"), stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True) as child:
            self.out = child.communicate(timeout=10)[0]
            self.assertEqual(child.returncode, rc, self.out)
            if self.events.exists():
                self.assertEqual(self.events.read_text().strip(), f"{child.pid} dead")

    def completed(self, number=8):
        self.assertFalse(self.lock.exists())
        self.assertFalse(list(self.run_dir.glob(".netapply.pending*")))
        self.assertEqual(self.done.read_text(), f"{number}\n")

    def test_plain_start(self):
        self.invoke("start")
        self.completed(7)

    def test_start_with_arrival(self):
        self.stub("run/test-tick", """#!/bin/sh
if [ ! -e run/once ]; then
    touch run/once
    ./network apply watchdog
fi
""")
        self.invoke("start")
        self.assertIn("watchdog= changed", self.out)
        self.completed()

    def test_timeout_and_concurrent_writer(self):
        for sup in ("wpa", "udhcpd"):
            (self.run_dir / f".es-{sup}-sup").write_text("0\n")
        self.invoke("apply", "c6link", arrival="watchdog")
        self.assertTrue(self.events.exists())
        self.assertIn("C6 re-init failed", self.out)
        self.assertIn("watchdog= changed", self.out)
        self.assertNotIn("ES_SDIO_PRELOADED", self.out)
        self.completed()

    def test_spontaneous(self):
        self.invoke("apply", "c6link", result="spontaneous", arrival="watchdog")
        self.assertIn("last reset cause: LAST", self.out)
        self.assertLess(self.out.index("ES_SDIO_PRELOADED"), self.out.index("watchdog= changed"))
        self.completed()

    def test_rebound(self):
        self.invoke("apply", "c6link", result="rebound")
        self.assertIn("ES_SDIO_PRELOADED", self.out)
        self.assertNotIn("last reset cause", self.out)
        self.completed()

    def test_mixed_batch(self):
        (self.run_dir / ".netapply.pending").write_text("watchdog\n")
        self.invoke("apply", "c6link")
        self.assertFalse(self.events.exists())
        self.assertIn("watchdog= changed", self.out)
        self.assertIn("wlan0 did not return", self.out)
        self.completed()

    def test_missing_worker(self):
        self.worker.unlink()
        self.invoke("apply", "c6link")
        self.assertEqual((self.driver / "bind").read_text(), "50083000.mmc\n")
        self.assertIn("did not come back by itself", self.out)
        self.completed()

    def test_exec_failure(self):
        self.worker.write_text("#!/no-such-interpreter\n")
        self.invoke("apply", "c6link")
        self.assertIn("wlan0 did not return", self.out)
        self.completed()

    def test_healthy(self):
        self.obs.write_text("status=ok\n")
        self.invoke("apply", "c6link")
        self.assertFalse(self.events.exists())
        self.assertIn("answers again", self.out)
        self.completed()

    def test_absent(self):
        self.obs.unlink()
        self.invoke("apply", "c6link")
        self.assertIn("no C6 driver", self.out)
        self.completed()

    def test_busy(self):
        self.lock.mkdir()
        owner = str(os.getpid())
        (self.lock / "pid").write_text(owner)
        (self.run_dir / ".sta-wait").touch()
        self.invoke("stop", rc=1)
        self.assertTrue((self.run_dir / ".sta-wait").exists())
        self.invoke("apply", "c6link")
        self.assertEqual((self.lock / "pid").read_text(), owner)
        self.assertFalse(self.events.exists())
        self.assertEqual(self.done.read_text(), "7\n")
        self.assertEqual([p.read_text() for p in self.run_dir.glob(".netapply.pending.req.*")],
                         ["c6link\n"])

    def test_dispatch_failure_and_next_writer(self):
        (self.root / "proc/modules").unlink()
        self.invoke("reload", rc=1)
        self.assertFalse(self.lock.exists())
        self.assertEqual(self.done.read_text(), "7\n")
        self.assertIn("failed while draining", self.out)
        self.assertEqual([p.read_text() for p in self.run_dir.glob(".netapply.pending.req.*")], ["full\n"])
        (self.root / "proc/modules").write_text("esp32_sdio 123\n")
        self.invoke("apply", "watchdog")
        self.assertIn("ES_SDIO_PRELOADED", self.out)
        self.completed()

    def test_unpublishable(self):
        shutil.rmtree(self.run_dir)
        self.invoke("apply", "wifi_link", rc=1)
        self.assertIn("cannot queue", self.out)

    def test_stock_update(self):
        for name in (".c6-stock-restore", ".c6-stock.lock"):
            d = self.run_dir / name
            d.mkdir()
            self.invoke("apply", "c6link", rc=1)
            self.assertFalse(self.events.exists())
            self.completed(7)
            d.rmdir()

    def test_invalid_completion(self):
        for owner, request, result in (("42", True, "rebound"), ("$$", False, "failed"),
                                       ("$$", True, "invalid")):
            self.lock.mkdir()
            setup = f"echo {owner} > run/.netapply.lock/pid"
            if request:
                setup += "\necho c6link > run/.netapply.pending.req.$$.0"
            self.invoke("--c6-finish", result, setup=setup, rc=1)
            self.assertTrue((self.lock / "pid").is_file())
            self.assertEqual(self.done.read_text(), "7\n")
            self.assertEqual(len(list(self.run_dir.glob(".netapply.pending.req.*"))), int(request))
            self.setUp()


if __name__ == "__main__":
    unittest.main()
