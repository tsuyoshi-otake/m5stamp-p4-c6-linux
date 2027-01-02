#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import os
from pathlib import Path
import runpy
import tempfile

lab = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'tools/kernel-lab.py'))
settings, configure = lab['settings'], lab['configure']


def rejects(fn, *args):
    try:
        fn(*args)
    except SystemExit:
        return
    raise AssertionError(args)


with tempfile.TemporaryDirectory() as work:
    path = Path(work) / 'config'
    for group in lab['GROUPS']:
        for variant in group:
            path.write_text('CONFIG_SMP=y\nCONFIG_LOG_BUF_SHIFT=17\n')
            opts = settings({'rows': 'bands,rows', 'zba': 'reservebits,zba'}.get(variant, variant))
            configure(path, opts)
            expected = path.read_bytes()
            configure(path, opts)
            assert path.read_bytes() == expected and 'CONFIG_SMP=y' in path.read_text()
            configure(path, opts, True)
            path.write_text('')
            rejects(configure, path, opts, True)
    for invalid in ('', 'log14,log16', 'log15,log15', 'log12', 'unknown'):
        rejects(settings, invalid)

layout = '48000000 T _start\n487ff000 B _end'
lab['check_layout'](layout, 0x780000)
rejects(lab['check_layout'], layout, 0x780001)
rejects(lab['check_layout'], layout.replace('ff000', 'ff001'), 1)
rejects(lab['check_layout'], layout.replace('4800', '0000'), 1)

os.environ['C68_DEAF_RESET'] = '1'
rejects(settings, 'idle')
del os.environ['C68_DEAF_RESET']
rejects(runpy.run_path(str(Path(__file__).resolve().parents[1] /
                           'tools/kernel-exports.py'))['imports'], Path(work), 'nm')
assert settings('pace,hrt')['HIGH_RES_TIMERS'] == 'y'
assert 'HIGH_RES_TIMERS' not in settings('pace')
assert len(settings('novector,novendor')) == 5
assert settings('direct,frag1')['SQUASHFS_FRAGMENT_CACHE_SIZE'] == '1'
rejects(settings, 'tiny,standard')
rejects(settings, 'zba')
rejects(settings, 'q128,q96')
assert len(settings('quietbug,nomisc,notrace')) == 3

storage = runpy.run_path(str(Path(__file__).resolve().parents[1] /
                             'tools/profile-kernel.py'))['printk_storage']
symbols = ['0 10000 b __log_buf', '10 6000 d _printk_rb_static_descs',
           '20 2c000 d _printk_rb_static_infos']
assert storage(symbols[:2]) is None
assert storage(symbols + symbols) == (65536, 24576, 180224)
