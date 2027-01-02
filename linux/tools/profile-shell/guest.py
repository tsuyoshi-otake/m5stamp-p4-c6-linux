#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Boot a disposable copy of a trusted local M3-lab image. Never flash it."""
from pathlib import Path
import argparse
import hashlib
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / 'tools'))
import p4linux as p4

START, END = 0x810000, 0xf10000
LEX = ('echo >/dev/ttyS0; /lex0 >/dev/ttyS0; /lex2 >/dev/ttyS0; '
       '/lex1 >/dev/ttyS0; echo MB_ZBS_STATUS=$? >/dev/ttyS0; '
       'echo MB_DONE >/dev/ttyS0; exec /bin/sh')


def image(args, work):
    mode = args.mode
    raw = args.image.read_bytes()
    if len(raw) != 16 << 20 or raw[START:START+4] != b'hsqs':
        raise ValueError('expected M3-lab 16 MiB flash layout')
    root = work / 'root'
    subprocess.run(['unsquashfs', '-no-progress', '-quiet', '-o', str(START),
                    '-d', root, args.image], check=True, stdout=subprocess.DEVNULL)

    def install(name, target):
        dst = root / target
        if not dst.resolve().is_relative_to(root) or dst.is_symlink():
            raise ValueError(target)
        shutil.copy(args.binaries / name, dst)
        dst.chmod(0o755)

    if mode == 'lex':
        for i in range(3):
            install(f'lex{i}', f'lex{i}')
    else:
        probe = mode in ('bench', 'stress', 'zbench')
        install('m5sh1' if mode == 'zbench' else 'm5sh2', 'usr/bin/m5sh')
        install('console-bench' if probe else 'console-wait', 'usr/sbin/console-wait')
        table = root / 'etc/inittab'
        entries = table.read_text()
        if probe:
            install('m5sh0', 'usr/bin/m5sh-c')
            install('bench', 'bench')
            entries += '\n::once:/bench' + (' stress' if mode == 'stress' else '') + '\n'
        else:
            init = '::sysinit:/etc/init.d/rcS'
            if entries.count(init) != 1:
                raise ValueError('expected one rcS entry')
            entries = entries.replace(init, init + '\n::sysinit:/bin/touch /run/m5sh')
            if mode == 'ssh':
                shutil.copyfile(HERE / 'loopback.sh', root / 'check-ssh')
                entries += '\n::once:/bin/sh /check-ssh\n'
        table.write_text(entries)
    packed = work / 'root.sq'
    subprocess.run(['mksquashfs', root, packed, '-comp', 'lz4', '-Xhc', '-b', '32k',
                    '-noappend', '-all-root', '-processors', '3', '-no-progress', '-quiet'],
                   check=True, stdout=subprocess.DEVNULL)
    if packed.stat().st_size > END - START:
        raise ValueError('rootfs too large')
    result = raw[:START] + packed.read_bytes().ljust(END - START, b'\xff') + raw[END:]
    return p4.uart_image(result, LEX) if mode == 'lex' else result


def run(args, work):
    raw = image(args, work)
    print(hashlib.sha256(raw).hexdigest(), flush=True)
    if args.mode == 'console':
        with args.output.open('xb') as out:
            out.write(raw)
        return
    p4.unpack(p4.asset('emu', args.cache), 'esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu',
              work / 'esp-emu')
    (work / 'esp-emu').chmod(0o700)
    p4.unpack(p4.asset('rom', args.cache), 'esp32p4_rev0_rom.elf', work / 'rev0.elf')
    (work / 'rev1.3.efuse').write_bytes(p4.EFUSE)
    (work / 'settings.json').write_text('{"autoupdate":false}\n')
    (work / 'p4.bin').write_bytes(raw)
    cmd = p4.COMMON + ['--chip', 'esp32p4', '--firmware', 'p4.bin', '--rom', 'rev0.elf',
                       '--efuse', 'rev1.3.efuse', '--psram-size', '32M', '--console', 'uart0',
                       '--timeout', '420s', '--exit-on', 'MB_DONE']
    # Keep private boot messages out of reports. UART may prefix the first marker with UU.
    with subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, cwd=work) as proc:
        done = False
        for raw_line in proc.stdout:
            line = raw_line.decode('ascii', 'replace').strip().removeprefix('UU')
            if line.startswith(('MB_', 'MB ')):
                print(line, flush=True)
                if line.startswith('MB_FAIL'):
                    proc.terminate()
                    break
                done = line == 'MB_DONE'
        if proc.wait() or not done:
            raise SystemExit('guest test failed or did not complete')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['bench', 'zbench', 'stress', 'lex', 'ssh', 'console'])
    parser.add_argument('image', type=Path)
    parser.add_argument('binaries', type=Path)
    parser.add_argument('--cache', type=Path, default=Path('p4-cache'))
    parser.add_argument('--output', type=Path, help='new opt-in image for p4linux.py --mode console')
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    if bool(args.output) != (args.mode == 'console'):
        parser.error('--output is required only for console')
    with tempfile.TemporaryDirectory() as tmp:
        run(args, Path(tmp))
