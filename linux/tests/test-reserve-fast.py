#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the actual new gate against the previous two-largest-runs rule."""
from pathlib import Path
import subprocess as sp
import tempfile

folder = Path(__file__).resolve().parents[1] / 'experiments'
patch = (folder / '0150-reserve.patch').read_text()
def added(text):
    return '\n'.join(line[1:] for line in text.splitlines()
                     if line.startswith('+') and not line.startswith('+++'))


# Reconstruct the gate from the actual patches, including context lines.
gate = '\n'.join(line[1:] for line in patch.splitlines()
                 if line.startswith(('+', ' ')) and not line.startswith('+++'))
gate = gate[gate.index('static bool reserve_chunk'):gate.index('static bool nommu_reserve_ok')]
extra = added((folder / '0151-reserve-bits.patch').read_text())
edges, branch = extra.split('\n\tif (need >')
bits = edges + '\n' + gate.replace('\twhile (start < nbits)',
                                   '\tif (need >' + branch + '\n\twhile (start < nbits)')
stub = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#define BITS_PER_LONG (sizeof(unsigned long)*8)
#define READ_ONCE(x) (x)
#define __ffs(x) __builtin_ctzl(x)
#define __fls(x) (BITS_PER_LONG-1-__builtin_clzl(x))
static unsigned long bit(const unsigned long *a, unsigned long n, unsigned long s, int v) {
    while(s<n && ((a[s/BITS_PER_LONG]>>(s%BITS_PER_LONG))&1)!=v) ++s;
    return s;
}
#define find_next_bit(a,n,s) bit(a,n,s,1)
#define find_next_zero_bit(a,n,s) bit(a,n,s,0)
"""
tests = r"""
int main(void) {
    unsigned long a[2][12];
    for(unsigned trial=0;trial<60000;trial++) {
        unsigned long first=0, second=0;
        unsigned long need=1+rand()%(8*BITS_PER_LONG*4096);
        unsigned long size=1+rand()%524288;
        if(trial%5==0) need=1+rand()%8192;
        if(trial%7==0) size=ULONG_MAX;
        bool ok=false, seen=false;
        for(int i=0;i<2;i++){
            unsigned n=rand()%(12*BITS_PER_LONG+1);
            for(int j=0;j<12;j++) a[i][j]=rand()%3 ? 0 : (unsigned long)rand() << (rand()%BITS_PER_LONG);
            if(trial%4==0) a[i][0]=~0UL;
            for(unsigned s=0,e;s<n;s=e+1){
                s=find_next_zero_bit(a[i],n,s);
                e=find_next_bit(a[i],n,s);
                unsigned long len=(e-s)*4096UL;
                if(len>first){second=first; first=len;}else if(len>second)second=len;
            }
            if(!ok) ok=reserve_chunk(a[i],n,12,need,size,&seen);
        }
        assert(ok==(second>=need || (first>=need && first-need>=size)));
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'check'
    for source in (gate, bits):
        sp.run(['cc', '-std=c11', '-O2', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
               input=stub+source+tests, text=True, check=True)
        sp.run([exe], check=True)
