#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""A driver can add an import even when another module still exports it."""
from pathlib import Path
import subprocess as sp
import sys
import tempfile

lab = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for variant, expected in [('exports', 'baseline'), ('both,log16,exports', 'both,log16'),
                              ('log16,exports,q128', 'log16,q128'), ('exports,pace', 'pace')]:
        r = sp.run(['bash', lab/'kernel-lab.sh', variant, tmp], capture_output=True, text=True)
        assert r.returncode and r.stderr.rstrip().endswith('first: ' + expected), r.stderr
    modules = root / 'modules'
    modules.mkdir()
    for name in ['esp32_sdio', 'configfs', 'usb_f_mass_storage', 'libcomposite',
                 'g_mass_storage', 'rng-core']:
        (modules / (name + '.ko')).write_text('         U old_symbol\n         w weak_ref\n')
    cmd = [sys.executable, lab/'tools/kernel-exports.py', modules]
    keep = Path(sp.check_output(cmd + [root, '--nm', 'cat'], text=True).strip())
    assert keep.read_text() == 'old_symbol\n'
    table = root/'Module.symvers'
    table.write_text('0x0 old_symbol vmlinux EXPORT_SYMBOL\n')
    verify = cmd + [keep, '--nm', 'cat', '--verify', table]
    sp.run(verify, check=True)
    (modules / 'esp32_sdio.ko').write_text(' U sysfs_notify\n')
    failure = sp.run(verify, capture_output=True, text=True)
    assert failure.returncode and "unresolved ['sysfs_notify']" in failure.stderr
    with table.open('a') as f:
        f.write('0x0 sysfs_notify vmlinux EXPORT_SYMBOL\n')
    failure = sp.run(verify, capture_output=True, text=True)
    assert failure.returncode and "new imports ['sysfs_notify']" in failure.stderr
