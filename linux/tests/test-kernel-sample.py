#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate the idle window and the separation between IRQ and CPU accounting."""
import contextlib
import copy
import io
from pathlib import Path
import runpy
import sys
import subprocess
import tempfile

sys.dont_write_bytecode = True
tools = Path(__file__).resolve().parents[1] / 'tools'
summarize = runpy.run_path(str(tools / 'sample-kernel.py'))['summarize']
start = {name: [42] for name in ('MemTotal', 'MemFree', 'MemAvailable', 'Slab',
                                 'SUnreclaim', 'largest_free', 'used',
                                 'system_alloc_fail', 'user_denied')}
start.update(uptime=[100.1], wlan=[0], systimer=[100, 100], ticks=[1]*10)
end = dict(start, uptime=[150.1], systimer=[12600, 12600],
           ticks=[1, 1, 4, 9997, 2, 1, 1, 1, 1, 1])
rows = dict(before=start, after=end)
capture = io.StringIO()
with contextlib.redirect_stdout(capture):
    summarize(rows, 50)
assert capture.getvalue().splitlines() == ['IRQ/s 500.0', 'busy ticks 3 of 10000']
for name, bad in [('wlan', [1]), ('systimer', [2, 100]), ('ticks', [0]),
                  ('uptime', [100.2]), ('systimer', [110])]:
    test = copy.deepcopy(rows)
    test['after'][name] = bad
    with contextlib.redirect_stdout(capture):
        try:
            summarize(test, 50)
        except ValueError:
            continue
    raise AssertionError(name)

# One line per timer, one column per hart. Include cross-hart interrupts.

with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    (root / 'uptime').write_text('1.00 2.00\n')
    (root / 'interrupts').write_text(
        ' CPU0 CPU1\n17: 110 2 CLIC esp32p4-systimer\n23: 3 170 CLIC esp32p4-systimer\n'
        'IPI0: 11 4 Rescheduling\nIPI1: 2 3 Call\n24: 9 1 usb\n')
    (root / 'stat').write_text('cpu 1 1 1 5 0 0 0 0\nctxt 202\nsoftirq 15 1 14\n')
    (root / 'meminfo').write_text('MemTotal: 32 kB\n')
    (root / 'nommu_pool').write_text('used 5\nscan1_largest 64\n')
    (root / 'p4_service').write_text('1 66 5 300 90 5 0\n')
    queue = root / 'sys/block/loop0/queue'
    queue.mkdir(parents=True)
    (queue / 'nr_requests').write_text('32\n')
    (root / 'cpuinfo').write_text('isa : rv32imafc_zbb\nhart isa : rv32imafc_zbb\n' * 2)
    script = (tools / 'profile-kernel-idle.sh').read_text().split('# One blocked read')[0]
    script = script.replace('/sys/kernel/board/', d + '/').replace('/proc/', d + '/')
    script = script.replace('/sys/', d + '/sys/')
    script += '\nmethod=1\nsnapshot before\necho "$sample"\n'
    results = subprocess.check_output(['sh', '-c', script], text=True).splitlines()
    for field in ['systimer 113 172', 'ipi 13 7', 'ctxt 202', 'softirq 15', 'zbb 2',
                  'loop0_requests 32', 'loops 1', 'scan1_largest 64', 'service_1_66 5 300 90 5 0']:
        assert 'K before ' + field in results
    (root / 'interrupts').write_text('17: 11 0 CLIC esp32p4-systimer\n')
    assert subprocess.call(['sh', '-c', script]) != 0

delta = runpy.run_path(str(tools / 'sample-kernel.py'))['service_delta']
blank = [0] * 19
assert delta(blank, blank) is None
assert delta(blank, [100, 90000, 1500, 98, 2] + [0] * 14) == (100, 90000, 2)
assert delta(blank, [1, 30000000, 30000000] + [0] * 15 + [1]) == (1, 30000000, None)
for bad in ([], [1] + [0] * 18, [0, -1] + [0] * 17):
    try:
        delta(blank, bad)
    except ValueError:
        continue
    raise AssertionError(bad)
