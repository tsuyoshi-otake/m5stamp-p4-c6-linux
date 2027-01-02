#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate bundled samples and reject truncated or reordered measurements."""
from pathlib import Path
import runpy
import tempfile

root = Path(__file__).resolve().parents[1]
module = runpy.run_path(str(root / 'tools/profile-squash/report.py'))
folder = root.parent / 'docs/benchmarks/2027-01-02-squashfs'
module['report'](folder)
data = (folder / 'lz4-32-1.txt').read_text()
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)/'log'
    for before, after in (('round 2 ', 'round 3 '), ('FS_PASS', 'FS_FAIL'),
                          ('PASS 120', 'PASS 119'), ('oom_kill 0', 'oom_kill 1')):
        path.write_text(data.replace(before, after, 1))
        try:
            module['parse'](path)
        except ValueError:
            continue
        raise ValueError(f"failed to reject {after}")
