#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Use disposable 16 MiB images only. Retain numeric measurement lines, never boot logs."""
from pathlib import Path
import argparse
import concurrent.futures as cf
import hashlib
import re
import shutil
import subprocess as sp
import sys
import tempfile

HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE.parents[2]/'tools'))
import p4linux as p4

START, END=0x810000,0xf10000


def digest(b):
    return hashlib.sha256(b).hexdigest()


def image(base,bins,variant,profile,wd):
    root=wd/'root'
    sp.run(['unsquashfs','-no-progress','-quiet','-processors','2','-o',str(START),
            '-d',root,base],check=True,stdout=sp.DEVNULL)
    raw=base.read_bytes()
    if len(raw)!=0x1000000 or raw[START:START+4]!=b'hsqs':
        raise ValueError("wrong flash layout")
    path=root/'etc/init.d/S05tmpfs'
    if path.is_symlink() or not path.read_bytes().startswith(b'#!/bin/sh'):
        raise ValueError('expected a legacy image')
    if variant in ('plain','roundtrip'):
        path.unlink()
        path.symlink_to('../../usr/lib/board/s05tmpfs')
        shutil.copy(bins/'plain',root/'usr/lib/board/s05tmpfs')
        if variant=='roundtrip':
            shutil.copyfile(HERE/'check.sh',root/'check')
            with (root/'etc/inittab').open('a') as fh:
                fh.write('\n::once:/bin/sh /check\n')
    elif variant=='bits':
        shutil.copy(bins/'bits',root/'bits')
    elif variant=='old':
        text=path.read_text()
        for needle,phase in [
            ('\tes_log "ES_BOOT_FAT BEGIN"','f'),
            ('\t# Initialize /boot files','r'),
            ('\t\tinstall_root_keys /boot/root_authorized_keys || true\n','a'),
            ('\t\t# main.py/main.sh/main','s'),
            ('\t\t# Flush and unmount','p'),
            ('\t# Deep Sleep (#56)','u')]:
            if text.count(needle)!=1:
                raise ValueError(needle)
            flag='\tprintf '+phase+' >&8\n'
            text=text.replace(needle,needle+flag if phase=='a' else flag+needle)
        path.write_text(text)
    else:
        shutil.copyfile(bins/variant,path)
    if variant in ('old','c','zbs'):
        shutil.copyfile(bins/'probe',root/'probe')
        (root/'probe').chmod(0o755)
        rc=root/'etc/init.d/rcS'
        start='"/etc/init.d/S05tmpfs"'
        line='\t\t\t"$i" start'
        if rc.read_text().count(line)!=1:
            raise ValueError("unexpected rcS")
        mode='profile' if profile else 'time'
        rc.write_text(rc.read_text().replace(line,
            '\t\t\tif [ "$i" = '+start+' ]; then /probe '+mode+'; else "$i" start; fi')+'\n/probe done\n')
    out=wd/'root.sq'
    sp.run(['mksquashfs',root,out,'-comp','lz4','-Xhc','-b','32k','-noappend',
            '-all-root','-processors','2','-no-progress','-quiet','-all-time','1700000000',
            '-mkfs-time','1700000000'],check=True,stdout=sp.DEVNULL)
    sq=out.read_bytes()
    if len(sq)>END-START:
        raise ValueError("rootfs too large")
    return raw[:START]+sq.ljust(END-START,b'\xff')+raw[END:]


def guest(cache,raw,save=False,legacy=False,bits=False,check=None,detached=False):
    with tempfile.TemporaryDirectory() as name:
        wd=Path(name)
        p4.unpack(p4.asset("emu",cache),"esp-emu-1.7.0-x86_64-unknown-linux-gnu/esp-emu",wd/"esp-emu")
        (wd/"esp-emu").chmod(0o700)
        (wd/'settings.json').write_text('{"autoupdate":false}\n')
        p4.unpack(p4.asset("rom",cache),"esp32p4_rev0_rom.elf",wd/"rev0.elf")
        (wd/"rev1.3.efuse").write_bytes(p4.EFUSE)
        if bits:
            raw=p4.uart_image(raw,'/bits >/dev/ttyS0; exec /bin/sh')
        (wd/'p4.bin').write_bytes(raw)
        cmd=p4.COMMON+["--chip","esp32p4","--firmware","p4.bin","--rom","rev0.elf",
                       "--efuse","rev1.3.efuse","--psram-size","32M","--console","uart0",
                       "--timeout","90s" if bits else "720s","--exit-on","S05_BITS_PASS" if bits else "S5_DONE"]
        if check:
            cmd[-1]='MB_DONE'
        if detached:
            (wd/'empty.json').write_text('{"parts":{}}')
            cmd+=['--usb-host','cosim','--cosim-board','empty.json']
        proc=sp.run(cmd+(['--save-state'] if save else []),cwd=wd,stdin=sp.DEVNULL,
                    stdout=sp.PIPE,stderr=sp.STDOUT,timeout=750)
        if check:
            failures=re.findall(rb'MB_FAIL [a-z_]+',proc.stdout)
            if (proc.returncode or failures or b'MB_PRIVATE_OK' not in proc.stdout
                    or check not in proc.stdout or b'MB_DONE' not in proc.stdout):
                raise RuntimeError(('roundtrip failed',proc.returncode,failures))
            return (wd/'p4.bin').read_bytes()
        if bits:
            if proc.returncode or b'S05_BITS_PASS' not in proc.stdout:
                raise RuntimeError('RV32 mask self-test failed')
            print('S05_BITS_PASS',file=sys.stderr,flush=True)
            return
        rows=[s for s in proc.stdout.decode(errors="replace").splitlines()
              if re.fullmatch(r'S5 (?:run|end|error)[a-z0-9 =_-]+',s)]
        if (legacy and len(rows)==3 and rows[0].startswith('S5 run status=256 ')
                and ' phases=6 ' in rows[0] and rows[1].startswith('S5 error=1 ')):
            # Preserve the old exit code in results (Tab5 can exit 1 after unmount).
            rows.pop(1)
        if proc.returncode or b'S5_DONE' not in proc.stdout or len(rows)!=2:
            raise RuntimeError((proc.returncode,rows))
        return ' '.join(rows), (wd/'p4.bin').read_bytes() if save else None


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base',type=Path)
    parser.add_argument('bins',type=Path)
    parser.add_argument('--configured',type=Path)
    parser.add_argument('--cache',type=Path,default=Path('p4-cache'))
    parser.add_argument('--variants',nargs='+',choices=['old','c','zbs'],default=['old','c','zbs'])
    parser.add_argument('--jobs',type=int,default=2)
    parser.add_argument('--rounds',type=int,default=5)
    args=parser.parse_args()
    if args.rounds < 1 or args.jobs < 1 or len(set(args.variants))!=len(args.variants):
        parser.error('require positive counts and distinct variants')
    args.cache.mkdir(parents=True,exist_ok=True)
    for asset in ('emu','rom'):
        p4.asset(asset,args.cache)
    if 'zbs' in args.variants:
        with tempfile.TemporaryDirectory() as td:
            guest(args.cache,image(args.base,args.bins,'bits',False,Path(td)),bits=True)
    images={}
    for variant in args.variants:
        for profile in [False,True]:
            with tempfile.TemporaryDirectory() as td:
                images[variant,profile]=image(args.base,args.bins,variant,profile,Path(td))
    first=images[args.variants[0],False]
    if args.configured:
        saved=args.configured.read_bytes()
    else:
        _,saved=guest(args.cache,first,True,legacy=args.variants[0]=="old")
    if len(saved)!=0x1000000 or saved[0xf40000:]==first[0xf40000:]:
        raise ValueError("expected a complete emulator image with saved configuration")
    def test(job):
        variant,kind,n=job
        raw=images[variant,n==0]
        if kind=='normal':
            raw=raw[:0xf40000]+saved[0xf40000:]
        row=guest(args.cache,raw,legacy=variant=="old")[0]
        print(variant,kind,n,digest(raw),row,flush=True)
    jobs=[(v,k,n) for n in range(args.rounds+1) for k in ('first','normal') for v in args.variants]
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(test,jobs))


if __name__=='__main__':
    main()
