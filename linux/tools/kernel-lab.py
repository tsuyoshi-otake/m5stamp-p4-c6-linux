#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Stage kernel experiments in a separate build tree and check resolved Kconfig."""
import argparse
import os
from pathlib import Path
import re
import subprocess

# A group may have only one active setting.
GROUPS = [
    {'depth32': dict(BLK_DEV_LOOP='y')},
    {'zba': dict(RISCV_ISA_ZBA='y', TOOLCHAIN_HAS_ZBA='y', RISCV_ALTERNATIVE='y')},
    {'irqcost': dict(PROC_FS='y')},
    {'smallfirst': dict(NOMMU_USERSPACE_POOL='y')},
    {'rxpair': dict(MMC='y')},
    {'rxguard': dict(MMC='y')},
    {'dce': dict(LD_DEAD_CODE_DATA_ELIMINATION='y')},
    {'loop2': dict(BLK_DEV_LOOP='y', BLK_DEV_LOOP_MIN_COUNT='2')},
    {f'log{n}': {'LOG_BUF_SHIFT': str(n)} for n in range(14, 18)},
    {'fixed': dict(PHYS_RAM_BASE_FIXED='y', PHYS_RAM_BASE='0x48000000', RELOCATABLE='n')},
    {'idle': dict(HZ_PERIODIC='n', NO_HZ_IDLE='y', HZ_250='y')},
    {'reserve': dict(NOMMU_USERSPACE_POOL='y'),
     'reservebits': dict(NOMMU_USERSPACE_POOL='y', RISCV_ISA_ZBB='y', TOOLCHAIN_HAS_ZBB='y')},
    {'exports': dict(TRIM_UNUSED_KSYMS='y')},
    {'hrt': dict(HIGH_RES_TIMERS='y')},
    {'pace': dict(MMC='y')},
    {'novector': dict(RISCV_ISA_V='n')},
    {'novendor': {f'RISCV_ISA_VENDOR_EXT_{v}': 'n'
                  for v in ('ANDES', 'MIPS', 'SIFIVE', 'THEAD')}},
    {'direct': dict(SQUASHFS_FILE_CACHE='n', SQUASHFS_FILE_DIRECT='y')},
    {'frag1': dict(SQUASHFS_EMBEDDED='y', SQUASHFS_FRAGMENT_CACHE_SIZE='1')},
    {'tiny': dict(SLUB_TINY='y'), 'standard': dict(SLUB_TINY='n')},
    {f'q{n}': dict(MMC='y') for n in (96, 128, 200)},
    {'quietbug': dict(DEBUG_BUGVERBOSE='n')},
    {'nomisc': dict(DEBUG_MISC='n')},
    {'notrace': dict(FTRACE='n')},
]


def settings(names):
    selected = names.split(',')
    if 'zba' in selected and 'reservebits' not in selected:
        raise SystemExit('zba requires reservebits')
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
    if 'idle' in selected and any(os.environ.get(k, '0') != '0' for k in
                                  ('C68_DEAF_TRACE', 'C68_DEAF_RESET', 'C68_MRET_TRACE',
                                   'C68_TIMER_OBSERVE')):
        raise SystemExit('periodic tick diagnostics conflict with tickless idle')
    if {'direct', 'frag1'}.intersection(selected):
        result.update(SQUASHFS_LZ4='y', SQUASHFS_ZLIB='y', SQUASHFS_DECOMP_SINGLE='y')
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


def check_layout(symbols, size):
    addresses = {}
    for line in symbols.splitlines():
        match = re.fullmatch(r'([0-9a-fA-F]+) +. +(_start|_end)', line)
        if match:
            addresses[match[2]] = int(match[1], 16)
    start = addresses.get('_start')
    if (start != 0x48000000 or not 0 < size <= 0x780000 or
            not start + size <= addresses.get('_end', 0) <= 0x487ff000):
        raise SystemExit(f'invalid fixed kernel or CPU1 handoff overlap: {addresses}, {size}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('config', type=Path)
    parser.add_argument('experiments', help='comma-separated choices from ' +
                        ', '.join(k for group in GROUPS for k in group))
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    opts = settings(args.experiments)
    if 'TRIM_UNUSED_KSYMS' in opts:
        keep = os.environ.get('P4_KEEP_SYMBOLS', '')
        if not Path(keep).is_file() or not re.fullmatch(r'/[a-zA-Z0-9_./-]+', keep):
            raise SystemExit('build baseline first and supply an absolute keep list')
        opts['UNUSED_KSYMS_WHITELIST'] = f'"{keep}"'
    configure(args.config, opts, args.check)
    if args.check and ('novendor' in args.experiments or 'novector' in args.experiments):
        configure(args.config, dict(RISCV_ISA_C='y', RISCV_ISA_FALLBACK='y',
                                    RISCV_ALTERNATIVE='y', RISCV_ISA_ZBA='y',
                                    RISCV_ISA_ZBB='y'), True)
        if 'CONFIG_RISCV_ISA_XTHEADVECTOR=y' in args.config.read_text().splitlines():
            raise SystemExit('unexpected T-Head vector support')
    if args.check and 'fixed' in args.experiments.split(','):
        tree = args.config.parent
        nm = tree.parents[1] / 'host/bin/riscv32-buildroot-linux-uclibc-nm'
        check_layout(subprocess.check_output([nm, tree / 'vmlinux'], text=True),
                     (tree / 'arch/riscv/boot/Image').stat().st_size)
    if args.check:
        configure(args.config, dict(SMP='y', NR_CPUS='2', ESP32P4_IPI='y', ESP32P4_CLIC='y',
                                    ESP32P4_SYSTIMER='y', MMU='n', PRINTK='y', BINFMT_FLAT='y',
                                    MODULES='y', STACKPROTECTOR_STRONG='y', BUG='y',
                                    FRAME_POINTER='y', PSTORE_RAM='y', ESP32P4_WDT='y'), True)


if __name__ == '__main__':
    main()
