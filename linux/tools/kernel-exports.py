#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Protect all strong imports of the shipped modules, including ESP-Hosted."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess


def imports(root, nm):
    modules = list(root.rglob('*.ko'))
    required = {'esp32_sdio', 'configfs', 'usb_f_mass_storage', 'libcomposite',
                'g_mass_storage', 'rng-core'}
    missing = required - {m.stem for m in modules}
    if missing:
        raise SystemExit(f'incomplete module set: {sorted(missing)}')
    names = set()
    for path in modules:
        output = subprocess.check_output([nm, '-u', path], text=True)
        strong = re.findall(r'^\s*U\s+(\S+)$', output, re.M)
        if not strong:
            raise SystemExit(f'no imports: {path}')
        names.update(strong)
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('modules', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--nm', default='nm')
    parser.add_argument('--verify', type=Path, help='Module.symvers of the new kernel')
    a = parser.parse_args()
    symbols = imports(a.modules, a.nm)
    if a.verify:
        exports = {s.split()[1] for s in a.verify.read_text().splitlines() if s.strip()}
        missing = symbols - exports
        added = symbols - set(a.output.read_text().splitlines())
        if missing or added:
            raise SystemExit(f'unresolved {sorted(missing)}, new imports {sorted(added)}')
    else:
        data = ''.join(name + '\n' for name in sorted(symbols)).encode()
        path = a.output / ('keep-' + hashlib.sha256(data).hexdigest())
        path.write_bytes(data)
        print(path.resolve())


if __name__ == '__main__':
    main()
