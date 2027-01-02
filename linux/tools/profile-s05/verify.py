#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Confirm stock boot, then edit and reboot a disposable emulator image."""
import argparse
from pathlib import Path
import subprocess as sp
import sys
import tempfile

from measure import HERE, digest, guest, image

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('board',choices=['stamp','tab5'])
    p.add_argument('base',type=Path)
    p.add_argument('bins',type=Path)
    p.add_argument('--cache',type=Path,default=Path('p4-cache'))
    args=p.parse_args()
    args.cache.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory() as name:
        wd=Path(name)
        raw=image(args.base,args.bins,'plain',False,wd)
        print('plain image',digest(raw),flush=True)
        fw=wd/'plain.bin'
        fw.write_bytes(raw)
        sp.run([sys.executable,HERE.parents[2]/'tools/p4linux.py',args.board,
                '--image',fw,'--mode','all','--cache',args.cache,'--logs',wd/'logs',
                '--timeout','720'],check=True)
    roundtrip(args)


def roundtrip(args):
    with tempfile.TemporaryDirectory() as name:
        wd=Path(name)
        raw=image(args.base,args.bins,'roundtrip',False,wd)
        if args.board=='stamp':
            # Inject a harmless file into the pristine drive BEFORE boot.
            # boot-edit refuses any access on boards with a USB controller.
            if raw[0xf80000:]!=b'\xff' * 0x80000:
                raise ValueError('expected an unused second slot and metadata')
            fat=wd/'fat.img'
            fat.write_bytes(raw[0xf40000:0xf80000])
            program=wd/'main.sh'
            program.write_bytes(b'id -u > /tmp/.s05-ran\r\n')
            sp.run(['mcopy','-o','-i',fat,program,'::main.sh'],check=True)
            raw=raw[:0xf40000]+fat.read_bytes()+raw[0xf80000:]
    saved=guest(args.cache,raw,save=True,check=b'MB_SAVED',detached=args.board=='stamp')
    if saved[0xf40000:]==raw[0xf40000:]:
        raise RuntimeError('flash did not change')
    print('PASS accounts, private files, unmount, hostname and main.sh saved',flush=True)
    again=guest(args.cache,saved,save=True,check=b'MB_REBOOT_READ_OK')
    if saved[0xf40000:]!=again[0xf40000:]:
        raise RuntimeError('unexpected change on reboot')
    print('PASS hostname, accounts, autorun UID 1000, A/B area unchanged')

if __name__=='__main__':
    main()
