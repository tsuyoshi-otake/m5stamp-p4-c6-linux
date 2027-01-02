#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Stage kernel experiments in a separate build tree and check resolved Kconfig."""
import argparse
import os
from pathlib import Path
import re

# A group may have only one active setting.
GROUPS = [
    {f'log{n}': {'LOG_BUF_SHIFT': str(n)} for n in range(14, 18)},
]


def settings(names):
    selected = names.split(',')
    known = {key for group in GROUPS for key in group}
    if set(selected) - known or len(set(selected)) != len(selected):
        raise SystemExit(f'unknown or repeated kernel experiment: {names}')
    result = {}
    for group in GROUPS:
        hits = set(selected).intersection(group)
        if len(hits) > 1:
            raise SystemExit(f'conflicting kernel experiments: {sorted(hits)}')
        for name in hits:
            result.update(group[name])
    return result


def configure(path, options, check=False):
    lines = path.read_text().splitlines()
    for key, value in options.items():
        name = 'CONFIG_' + key
        wanted = f'{name}={value}' if value != 'n' else f'# {name} is not set'
        old = [s for s in lines if s.startswith(name + '=') or s == f'# {name} is not set']
        if check:
            if old != [wanted]:
                raise SystemExit(f'kernel experiment rejected: expected {wanted}, found {old}')
        else:
            lines = [s for s in lines if s not in old]
            lines.append(wanted)
    if not check:
        path.write_text('\n'.join(lines) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('config', type=Path)
    parser.add_argument('experiments', help='comma-separated choices from ' +
                        ', '.join(k for group in GROUPS for k in group))
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    opts = settings(args.experiments)
    configure(args.config, opts, args.check)
    if args.check:
        configure(args.config, dict(SMP='y', MMU='n', PRINTK='y', BINFMT_FLAT='y',
                                    MODULES='y', STACKPROTECTOR_STRONG='y'), True)


if __name__ == '__main__':
    main()
