#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compile the write loop from patch 0072 against a fault-injecting flash."""
from pathlib import Path
import subprocess as sp
import tempfile

patch = Path(__file__).resolve().parents[1] / "kernel-patches/0072-esp32p4-bootflash.patch"
sp.run(["git", "apply", "--stat", str(patch)], check=True, stdout=sp.DEVNULL)
code = "\n".join(s[1:] for s in patch.read_text().splitlines() if s.startswith("+"))
loop = code[code.index("static int write_slot("):code.index("static int write_meta(")]
assert code.count("cond_resched();") == 1
source = """
#include <assert.h>
#include <string.h>
typedef unsigned u32;
typedef unsigned char u8;
enum { FLASH_SECTOR=4096, FLASH_PAGE=256, BOOT_IMAGE_BYTES=64*FLASH_SECTOR };
static u8 flash[BOOT_IMAGE_BYTES], input[BOOT_IMAGE_BYTES], sector_buf[FLASH_SECTOR];
static int fail, erases, pages, yields;
static int flash_read(u32 addr, u8 *dst, u32 n) {
    if (fail==1) return -1;
    memcpy(dst, flash+addr, n); return 0;
}
static int flash_erase_sector(u32 addr) {
    if (fail==2) return -2;
    erases++; memset(flash+addr,255,FLASH_SECTOR); return 0;
}
static int flash_program(u32 addr, const u8 *buf, u32 n) {
    if (fail==3 && pages==8) return -3;
    pages++; memcpy(flash+addr,buf,n); return 0;
}
static void cond_resched(void) {
    assert(pages==erases*16 && erases==yields+1);
    yields++;
}
""" + loop + """
int main(void) {
    assert(write_slot(0,input)==0 && !yields);
    input[123]=input[BOOT_IMAGE_BYTES-1]=9;
    assert(write_slot(0,input)==2 && yields==2);
    assert(!memcmp(input,flash,sizeof(input)));
    memset(input,4,sizeof(input));
    assert(write_slot(0,input)==64 && yields==66);
    assert(!memcmp(input,flash,sizeof(input)));
    for (fail=1; fail<=3; ++fail) {
        pages=erases=yields=0;
        memset(flash,0,sizeof(flash));
        assert(write_slot(0,input)==-fail && yields==0);
    }
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "check"
    sp.run(["cc", "-std=c11", "-Wall", "-Werror", "-x", "c", "-", "-o", binary],
           input=source, text=True, check=True)
    sp.run([binary], check=True)
print("PASS write_slot dirty-sector yields and failure propagation")
