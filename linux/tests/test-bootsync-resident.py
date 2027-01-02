#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Keep the shell recovery path transient on current M3-lab images (#47)."""
from pathlib import Path
import re
import subprocess as sp
import tempfile

linux = Path(__file__).resolve().parents[1]
entry = "usr/sbin/bootsyncd"
native = "/usr/lib/board/bootsyncd"
wrapper = (linux / "m3-lab/rootfs-overlay" / entry).read_text()
begin = wrapper.index(f"if [ -x {native} ]; then")
handoff = wrapper[begin:wrapper.index(": > /run/.bootsync-ready", begin)]
with tempfile.TemporaryDirectory() as td:
    helper = Path(td) / "resident"
    script = 'echo $$\n' + handoff.replace(native, str(helper)) + 'echo fallback\n'
    def run():
        return sp.check_output(["sh", "-c", script], text=True).splitlines()
    assert run()[-1] == "fallback"
    helper.write_text("#!/bin/sh\necho $$\nexit 0\n")
    helper.chmod(0o700)
    pid, new_pid = run()
    assert pid == new_pid
samples = (linux / "tests/console-init/samples-new.txt").read_text()
for point in ("before", "after"):
    resident = re.findall(r"IDLE " + point + r" process (\d+) \(bootsyncd\) (\d+)", samples)
    assert len(resident) == 3 and all(int(vsize) == 36*1024 for _, vsize in resident)
print("PASS native bootsync handoff, legacy fallback and 3 recorded idle windows")
