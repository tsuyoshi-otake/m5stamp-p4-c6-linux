#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the actual S40network queue, exec handoff and completion in a private tree."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "m3-lab/rootfs-overlay/etc/init.d/S40network"
SCRIPT = SOURCE.read_text()
TAB5 = "C6_STOCK_LOCK=" in SCRIPT

# All three phases must see the original owner and the unacknowledged batch.
CHECK = """
record() {
    read -r owner < run/.netapply.lock/pid || exit 91
    read -r count < run/.netapply.done || exit 92
    [ "$owner" = "$$" ] && [ "$count" = 7 ] || exit 93
    echo "$$ $*" >> events
}
"""
WORKER = """#!/bin/sh
set -eu
""" + CHECK + """
record worker "$@"
read -r req < "run/.netapply.pending.req.$$.0"
[ "$req" = c6link ]
# A second caller must queue its key and leave the running owner alone.
if [ -n "$ARRIVAL" ]; then
    ./S40network apply "$ARRIVAL"
    record queued
fi
exec ./S40network --c6-finish "$RESULT"
"""


def isolated_script():
    # Redirect all runtime paths, including the board and observation probes.
    script = re.sub(r"(?<![\w/])/(run|usr|proc|sys|dev|var|etc|tmp)/", r"./\1/", SCRIPT)
    stubs = {
        "net_tick": ":",
        "start": 'record start; if [ -n "$ARRIVAL" ]; then ./S40network apply "$ARRIVAL"; fi',
        "net_note": 'echo "$1" >> notes',
        "stop_udhcpd": 'record dhcp; if [ "$RECOVER" = 1 ]; then echo status=ok > "$C6_OBS"; fi',
        "sig_if_running": 'record signal "$@"',
        "stop_wpa": "record wpa",
        "net_reload_seq": "record reload",
        "c6_reinit": "record conventional; return 1",
    }
    for name, body in stubs.items():
        script, n = re.subn(rf"^{name}\(\) \{{.*?^}}", f"{name}() {{ {body}; }}",
                            script, flags=re.M | re.S)
        assert n == 1, name
    script = script.replace("net_dispatch() {", 'net_dispatch() {\n\trecord dispatch "$@"')
    mocks = CHECK + """
kill() { [ "$1" = -0 ]; }
ifconfig() { record ifconfig "$@"; }
dmesg() { echo 'print_reset_reason: FIRST'; echo 'print_reset_reason: LAST'; }
"""
    return script.replace("#!/bin/sh", "#!/bin/sh\n" + mocks, 1)


class Recovery(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for folder in ("bin", "run", "dev", "proc", "sys/class/net", "usr/lib/board",
                       "sys/bus/platform/devices/50083000.mmc", "sys/bus/platform/drivers/dw_mmc"):
            (self.root / folder).mkdir(parents=True)
        # No networking tools, driver utilities or service commands on PATH.
        for tool in ("mkdir", "mv", "rm", "rmdir", "mkfifo", "sed"):
            (self.root / "bin" / tool).symlink_to(shutil.which(tool))
        (self.root / "sys/bus/platform/drivers/dw_mmc/bind").touch()
        self.obs = self.root / "proc/esp32_sdio_h2c_obs"
        self.obs.write_text("status=no_func\n")
        self.run_dir = self.root / "run"
        self.lock = self.run_dir / ".netapply.lock"
        self.done = self.run_dir / ".netapply.done"
        self.done.write_text("7\n")
        self.worker = self.root / "usr/lib/board/c6-recover"
        self.script = self.root / "S40network"
        for path, text in ((self.worker, WORKER), (self.script, isolated_script())):
            path.write_text(text)
            path.chmod(0o755)
        for log in ("events", "notes"):
            (self.root / log).touch()

    def apply(self, result="failed", arrival="", recover="", args=("apply", "c6link"), rc=0, setup=""):
        env = dict(PATH=str(self.root / "bin"), RESULT=result, ARRIVAL=arrival, RECOVER=recover)
        command = [self.script, *args]
        if setup:
            # Build PID-dependent fixtures in the process that will exec the script.
            command = ["/bin/sh", "-ec", setup + '\nexec "$@"', "setup", *command]
        with subprocess.Popen(command, cwd=self.root, env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as proc:
            output, _ = proc.communicate(timeout=5)
        self.assertEqual(proc.returncode, rc, output)
        self.events = []
        for line in (self.root / "events").read_text().splitlines():
            pid, event = line.split(" ", 1)
            self.assertEqual(int(pid), proc.pid)
            self.events.append(event)
        self.notes = (self.root / "notes").read_text()
        self.assertFalse(self.lock.with_name(".netapply.lock.guard").exists())

    def completed(self):
        self.assertEqual(self.done.read_text(), "8\n")
        self.assertFalse(self.lock.exists())
        self.assertFalse(list(self.run_dir.glob(".netapply.pending*")))

    def test_plain_start(self):
        self.apply(args=("start",))
        self.assertEqual(self.events[-1], "start")
        self.assertFalse(self.lock.exists())
        self.assertEqual(self.done.read_text(), "7\n")

    def test_start_with_arrival(self):
        self.apply(args=("start",), arrival="watchdog")
        self.assertEqual(self.events[-2:], ["start", "dispatch watchdog"])
        self.completed()

    def test_timeout_and_concurrent_writer(self):
        self.apply(arrival="watchdog")
        self.assertEqual(self.events, ["dhcp", "signal udhcpc TERM", "wpa", "ifconfig wlan0 down",
                                       "worker dead", "queued", "dispatch watchdog"])
        self.assertIn("C6 re-init failed", self.notes)
        self.assertIn("watchdog= changed", self.notes)
        self.completed()

    def test_spontaneous(self):
        self.apply("spontaneous", arrival="watchdog")
        self.assertEqual(self.events[-4:], ["worker dead", "queued", "reload", "dispatch watchdog"])
        self.assertIn("last reset cause: LAST", self.notes)
        self.completed()

    def test_rebound(self):
        self.apply("rebound", recover="1")
        self.assertEqual(self.events[-2:], ["worker alive", "reload"])
        self.assertNotIn("last reset cause", self.notes)
        self.completed()

    def test_mixed_batch(self):
        (self.run_dir / ".netapply.pending").write_text("watchdog\n")
        self.apply()
        self.assertEqual(self.events, ["dispatch watchdog c6link", "dhcp", "signal udhcpc TERM",
                                       "conventional"])
        self.completed()

    def test_missing_worker(self):
        self.worker.unlink()
        self.apply()
        self.assertIn("conventional", self.events)
        self.completed()

    def test_healthy(self):
        self.obs.write_text("status=ok\n")
        self.apply()
        self.assertEqual(self.events, [])
        self.assertIn("answers again", self.notes)
        self.completed()

    def test_absent(self):
        self.obs.unlink()
        self.apply()
        self.assertEqual(self.events, [])
        self.assertIn("no C6 driver", self.notes)
        self.completed()

    def test_busy(self):
        self.lock.mkdir()
        (self.lock / "pid").write_text("42\n")
        self.apply()
        self.assertEqual((self.lock / "pid").read_text(), "42\n")
        self.assertEqual(self.events, [])
        self.assertEqual(self.done.read_text(), "7\n")
        self.assertEqual([p.read_text() for p in self.run_dir.glob(".netapply.pending.req.*")],
                         ["c6link\n"])

    def test_stock_update(self):
        (self.run_dir / (".c6-stock-restore" if TAB5 else ".c6-stock.lock")).mkdir()
        self.apply(rc=1 if TAB5 else 0)
        self.assertFalse(self.lock.exists())
        self.assertEqual(self.done.read_text(), "7\n")
        self.assertEqual(self.events, [])

    def reject_completion(self, owner="$$", request=True, result="rebound"):
        self.lock.mkdir()
        setup = f"echo {owner} > run/.netapply.lock/pid"
        if request:
            setup += "\necho c6link > run/.netapply.pending.req.$$.0"
        self.apply(args=("--c6-finish", result), rc=1, setup=setup)
        self.assertTrue((self.lock / "pid").is_file())
        if owner != "$$":
            self.assertEqual((self.lock / "pid").read_text().strip(), owner)
        self.assertEqual([p.read_text() for p in self.run_dir.glob(".netapply.pending.req.*")],
                         ["c6link\n"] if request else [])
        self.assertEqual(self.done.read_text(), "7\n")
        self.assertEqual(self.events, [])

    def test_wrong_owner(self):
        self.reject_completion(owner="42")

    def test_missing_request(self):
        self.reject_completion(request=False)

    def test_unknown_result(self):
        self.reject_completion(result="invalid")


if __name__ == "__main__":
    unittest.main()
