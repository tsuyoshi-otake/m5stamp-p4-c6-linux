#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Measure a trusted, combined 16 MiB image. Never save raw console data."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess as sp
import sys
import tempfile
import threading

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / 'profile-bootsync'))
from measure import START, END, p4


def repack(image, directory, warm, duration):
    original = image.read_bytes()
    if len(original) != 16 << 20 or original[START:START+4] != b'hsqs':
        raise ValueError('expected a combined 16 MiB M3-lab guest')
    root = directory / 'root'
    sp.run(['unsquashfs', '-processors', '1', '-q', '-no-progress', '-o', str(START),
            '-d', root, image], check=True, stdout=sp.DEVNULL)
    init = root / 'etc/inittab'
    if not init.resolve().is_relative_to(root) or init.is_symlink():
        raise ValueError('invalid inittab')
    with (root / 'kprobe').open('x') as probe:
        probe.write('exec >/dev/ttyGS1 2>/dev/null\necho\ntrap "echo K_END" EXIT\n')
        probe.write((HERE / 'profile-kernel-idle.sh').read_text())
    with init.open('a') as target:
        target.write(f'\n::once:/bin/sh /kprobe {warm} {duration}\n')
    sq = directory / 'probe.sq'
    sp.run(['mksquashfs', root, sq, '-comp', 'lz4', '-Xhc', '-b', '32k',
            '-processors', '1', '-all-root', '-noappend', '-quiet', '-no-progress',
            '-all-time', '1700000000', '-mkfs-time', '1700000000'],
           check=True, stdout=sp.DEVNULL)
    data = sq.read_bytes()
    if len(data) > END - START:
        raise ValueError('rootfs overflow')
    return original[:START] + data.ljust(END - START, b'\xff') + original[END:]


def service_delta(first, last):
    """Return interval totals and the exclusive p99 bucket bound in us."""
    if len(first) != 19 or len(last) != 19:
        raise ValueError('bad service record')
    count, ns, _, *bins = [y - x for x, y in zip(first, last)]
    if min(count, ns, *bins) < 0 or sum(bins) != count or last[2] < first[2]:
        raise ValueError('reset or inconsistent service histogram')
    if not count:
        return None
    target = (count * 99 + 99) // 100
    for index, events in enumerate(bins):
        target -= events
        if target <= 0:
            return count, ns, (1 << index) if index < 15 else None


def summarize(rows, duration):
    before, after = rows['before'], rows['after']
    for key in ('uptime', 'wlan', 'systimer', 'ticks'):
        if not before.get(key) or not after.get(key):
            raise ValueError('missing guest counter: ' + key)
    elapsed = after['uptime'][0] - before['uptime'][0]
    if abs(elapsed - duration) > max(0.5, duration * 0.05):
        raise ValueError('invalid observation window')
    if before['wlan'] != after['wlan']:
        raise ValueError('radio changed state')
    for name in ('systimer', 'ticks'):
        a, b = before[name], after[name]
        if len(a) != len(b) or len(a) < (2 if name == 'systimer' else 8):
            raise ValueError(name)
        diff = [y-x for x, y in zip(a, b)]
        if min(diff) < 0:
            raise ValueError('counter reset')
        if name == 'systimer':
            print('IRQ/s', round(sum(diff)/elapsed, 2))
        else:
            print('busy ticks', sum(diff[:3]+diff[5:8]), 'of', sum(diff[:8]))
    for key in sorted(set(before) | set(after)):
        if key.startswith('service_'):
            delta = service_delta(before.get(key, [0] * 19), after.get(key, []))
            if delta:
                count, ns, upper = delta
                bucket = f'<{upper}' if upper else '>=16384'
                print(key, 'calls', count, 'ns', ns, 'p99_us', bucket,
                      'max_since_boot_ns', after[key][2])
    for key in ('MemTotal', 'MemFree', 'MemAvailable', 'Slab', 'SUnreclaim',
                'largest_free', 'used', 'system_alloc_fail', 'user_denied'):
        if key not in before or key not in after:
            raise ValueError('missing ' + key)


def run(args, wd):
    raw = repack(args.image, wd, args.warm, args.duration)
    if args.emulator_zbb or args.emulator_zba or args.timer_control:
        raw = p4.emulator_dtb(raw, args.dtc, args.timer_control, zba=args.emulator_zba)
    print('INPUT', hashlib.sha256(args.image.read_bytes()).hexdigest())
    print('PROBE', hashlib.sha256(raw).hexdigest(), flush=True)
    p4.unpack(p4.asset('emu', args.cache), 'esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu', wd / 'esp-emu')
    (wd / 'esp-emu').chmod(0o700)
    p4.unpack(p4.asset('rom', args.cache), 'esp32p4_rev0_rom.elf', wd / 'rev0.elf')
    (wd / 'rev1.3.efuse').write_bytes(p4.EFUSE)
    (wd / 'settings.json').write_text('{"autoupdate":false}\n')
    (wd / 'p4.bin').write_bytes(raw)
    cmd = p4.COMMON + ['--chip', 'esp32p4', '--firmware', 'p4.bin', '--rom', 'rev0.elf',
                       '--efuse', 'rev1.3.efuse', '--psram-size', '32M', '--console', 'usb-jtag',
                       '--timeout', '900s', '--exit-on', 'K_END']
    rows = {'before': {}, 'after': {}}
    complete = panic = False
    with sp.Popen(cmd, cwd=wd, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as proc:
        guard = threading.Timer(960, proc.kill)
        guard.start()
        try:
            for line in proc.stdout:
                line = line.decode('ascii', 'replace').strip()
                if p4.PANIC.search(line):
                    panic = True
                match = re.fullmatch(r'K (before|after) ([a-zA-Z_][a-zA-Z_0-9]*) +([0-9., ]+)', line)
                if match:
                    phase, name, values = match.groups()
                    rows[phase][name] = [float(x) if '.' in x else int(x)
                                         for x in values.replace(',', ' ').split()]
                    print(line, flush=True)
                if line.endswith('K_END'):
                    complete = True
            status = proc.wait()
        finally:
            guard.cancel()
            if proc.poll() is None:
                proc.kill()
    if status or panic or not complete:
        raise ValueError(f'incomplete guest, exit {status}, panic {panic}, end marker {complete}')
    summarize(rows, args.duration)
    if args.emulator_zba and rows['after'].get('zba') != [2]:
        raise ValueError('Zba not recognized on both emulated CPUs')
    if (args.emulator_zbb or args.emulator_zba) and rows['after'].get('zbb') != [2]:
        raise ValueError('Zbb not recognized on both emulated CPUs')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('image', type=Path)
    ap.add_argument('--cache', type=Path, required=True)
    ap.add_argument('--warm', type=int, default=180)
    ap.add_argument('--duration', type=int, default=50)
    dtb = ap.add_mutually_exclusive_group()
    dtb.add_argument('--timer-control', choices=('lowres', 'periodic'),
                     help='disable high resolution timers or also restore periodic ticks')
    dtb.add_argument('--emulator-zbb', action='store_true',
                     help='advertise Zbb on both emulated harts in RAM only')
    dtb.add_argument('--emulator-zba', action='store_true', help='trial Zba and Zbb together')
    ap.add_argument('--dtc', default='dtc')
    args = ap.parse_args()
    if args.warm < 0 or args.duration < 1:
        ap.error('invalid time interval')
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
