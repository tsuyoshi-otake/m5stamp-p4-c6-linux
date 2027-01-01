#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate and summarize *only* probe fields from a disposable P4 guest log."""
from decimal import Decimal
from pathlib import Path
from statistics import median
import sys


def require(ok, name):
    if not ok:
        raise ValueError(name)


def services(rows):
    for tag in ['IDLE_SAMPLE_COMPLETE', 'SVC_COMPLETE', 'SVC rotated 210',
                'SVC logs OK', 'SVC ssh OK', 'SVC respawn OK']:
        require(rows.count(tag) == 1, tag)
    require(any('warmup 65 seconds 50 wait fifo' in s for s in rows), 'idle parameters')

    def snapshot(phase):
        data = [line.split()[2:] for line in rows if line.startswith('IDLE ' + phase + ' ')]
        fields = {p[0]: p[1:] for p in data}
        require(fields['wlan0'] == ['absent'], 'unexpected wlan0')
        memory = {(p[1], p[2]): int(p[3]) for p in data
                  if p[0] == 'process' and p[2] != '(probe)'}
        sched = {(p[1], p[2]): (Decimal(p[3]), int(p[4])) for p in data if p[0] == 'sched'}
        require(memory.keys() == sched.keys(), 'scheduler coverage')
        require(fields['used_without_probe'] == fields['vsize_without_probe']
                == [str(sum(memory.values()))], 'pool balance')
        for p in data:
            if p[0] == 'pool' and p[1] in ['alloc_fail', 'fallback', 'user_denied', 'system_alloc_fail']:
                require(p[2] == '0', p[1])
        return memory, sched, list(map(int, fields['cpu']))

    before, start, c0 = snapshot('before')
    after, end, c1 = snapshot('after')
    require(before == after, 'unstable idle processes')
    print('idle KiB', sum(after.values()) // 1024)
    for name in ['init', 'inetd', 'syslogd', 'bootsyncd']:
        matches = [p for p in after if p[1] == '(' + name + ')']
        require(len(matches) == 1, name)
        p = matches[0]
        print(name, 'KiB', after[p] // 1024, 'ms', end[p][0] - start[p][0],
              'switches', end[p][1] - start[p][1])
    delta = [v - u for u, v in zip(c0[:8], c1[:8])]
    print('idle processes ms', sum(end[p][0] - start[p][0] for p in after),
          'busy ticks', sum(delta) - sum(delta[3:5]), '/', sum(delta))
    for task in ['log', 'net', 'init']:
        pair = [r.split() for r in rows if r.startswith(('SVC ' + task + '0 ', 'SVC ' + task + '1 '))]
        require([p[1] for p in pair] == [task + '0', task + '1']
                and pair[0][2] == pair[1][2], task)
        print(task, 'ms', Decimal(pair[1][3]) - Decimal(pair[0][3]))


def lease(rows):
    require('DTEST hook OK' in rows, 'lease hook')
    times, peaks = [], []
    for row in rows:
        if not row.startswith('LEASE '):
            continue
        _, mode, *fields = row.split()
        item = dict(x.split('=') for x in fields)
        require(item['status'] == item['retained'] == '0', 'lease status or retained bytes')
        if mode == 'time':
            times.append(int(item['cpu_us']))
        elif mode == 'mem':
            require(int(item['samples']) > 0, 'missing peak')
            peaks.append(int(item['peak']) // 1024)
    require(len(times) == len(peaks) == 3, 'lease trials')
    print('bound callback median us', median(times), 'sampled peak KiB', median(peaks))


def dhcp(rows):
    require([r.split('=')[1] for r in rows if r.startswith('DPEER recv=')]
            == list('133713'), 'client sequence')
    for mask in ['24', '27']:
        require('DPEER PASS /' + mask + ' offer ack renew release-reuse' in rows
                and 'DTEST peer' + mask + ' rc=0' in rows, 'server /' + mask)
    points = {}
    for row in rows:
        if row.startswith('DTEST ') and '(udhcp' in row:
            _, key, name, pid, size, ms, switches = row.split()
            points[key] = (name, pid, int(size) // 1024, Decimal(ms), int(switches))
    for a, b, c in [('bound', 'cidle', 'renew'), ('ready24', 'idle24', 'served24'),
                    ('ready27', 'idle27', 'served27')]:
        start, idle, end = points[a], points[b], points[c]
        require(start[:3] == idle[:3] == end[:3], a)
        print(a, 'KiB', start[2], 'initial ms', start[3], 'idle ms', idle[3] - start[3],
              'idle switches', idle[4] - start[4], c, 'ms', end[3] - idle[3])
    require(points['release'][:3] == points['renew'][:3], 'release')
    print('release ms', points['release'][3] - points['renew'][3])


def report(path):
    rows = Path(path).read_text(errors='replace').splitlines()
    for error in ['reloc outside', 'Kernel panic', 'unhandled signal', 'DTEST FAIL', 'SVC FAIL']:
        require(not any(error in row for row in rows), error)
    if 'SVC_COMPLETE' in rows:
        services(rows)
    else:
        require('DTEST_DONE' in rows, 'incomplete test')
        if 'DTEST client_end' in rows:
            dhcp(rows)
        if 'DTEST hook OK' in rows or 'DTEST client_end' not in rows:
            lease(rows)


if __name__ == '__main__':
    if not sys.argv[1:]:
        sys.exit('usage: report.py GUEST_LOG ...')
    for filename in sys.argv[1:]:
        print(Path(filename).name)
        report(filename)
