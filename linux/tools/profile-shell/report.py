#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate paired m5sh probe output and summarize guest timings."""
from pathlib import Path
from statistics import median
import sys

MODES = ('hush', 'm5sh', 'm5sh-c')
COMMANDS = ('echo', 'pwd', 'ls', 'cat', 'uname', 'xls', 'xcat', 'long')
PHASES = ('before', 'wait', 'prompt', 'idle', 'external', 'after')


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def read_trial(lines):
    trial = {mode: {} for mode in MODES}
    for line in lines:
        if not line.startswith('MB '):
            continue
        _, mode, kind, *fields = line.split()
        key = 'end' if kind == 'end' else fields.pop(0)
        check(key not in trial[mode], key)
        data = {}
        for entry in fields:
            name, value = entry.split('=')
            data[name] = list(map(int, value.split(','))) if name == 'us' else int(value)
        trial[mode][key] = data
    for name, results in trial.items():
        check(set(results) == set(PHASES + COMMANDS + ('end',)), name)
        check(results['end']['status'] == 0, 'exit status')
        for key in PHASES:
            check(results[key]['alloc_fail'] == 0, 'pool allocation')
        for key in ('used', 'largest'):
            check(results['before'][key] == results['after'][key], 'pool recovery')
        for key in ('wait', 'prompt', 'idle'):
            row = results[key]
            check(row['used'] - results['before']['used'] == row['shell'], 'pool delta')
        for cmd in COMMANDS:
            check(len(results[cmd]['us']) == 20 and min(results[cmd]['us']) > 0, cmd)
    return trial


def read_files(paths):
    trials = []
    for path in paths:
        lines = Path(path).read_text().splitlines()
        while 'MB_START' in lines:
            lines = lines[lines.index('MB_START')+1:]
            end = lines.index('MB_DONE')
            trials.append(read_trial(lines[:end]))
            lines = lines[end+1:]
    check(trials, 'no paired timings')
    return trials


def report(trials):
    print('boots', len(trials))
    for name in MODES:
        def mid(fn):
            return median(fn(t[name]) for t in trials)
        print(name, 'pool KiB', [mid(lambda t: t[p]['used'] / 1024) for p in PHASES])
        print('shell KiB', mid(lambda t: t['prompt']['shell'] / 1024),
              'idle ns', mid(lambda t: t['idle']['cpu_ns'] - t['prompt']['cpu_ns']),
              'session CPU ms', mid(lambda t: (t['end']['user_us'] + t['end']['sys_us']) / 1000))
    print('command', *MODES, '(median/p95 us)')
    for cmd in COMMANDS:
        result = []
        for name in MODES:
            times = sorted(v for t in trials for v in t[name][cmd]['us'])
            result.append(f'{median(times):g}/{times[(len(times)*95-1)//100]}')
        print(cmd, *result)


if __name__ == '__main__':
    report(read_files(sys.argv[1:]))
