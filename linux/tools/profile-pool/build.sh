#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Disposable Stamp P4 lab guests only.
set -eu
unset CDPATH
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
pkg=linux/buildroot-external/package
src=$root/$pkg/bootsyncd/src
flat=$here/../profile-config
out=${1:?output directory}
: "${UC_HEADERS:?target headers}" "${UC_LIB:?uClibc directory}" "${UC_UAPI:?Linux UAPI}"
prefix=${CROSS_COMPILE:-riscv64-unknown-elf-}
mkdir -p "$out"
name=pool-probe
path=$here/probe.c
"${prefix}gcc" -fstack-usage -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
	-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
	-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
	-nostdlib -fno-stack-protector -DBOOTSYNC_RV32 -ffreestanding -I"$src" \
	-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections "$src/start.S" "$path" \
	-L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group -o "$out/$name.elf"
python3 "$flat/pack.py" "$out/$name.elf" "$out/$name"
printf '\000\000\100\000' | dd of="$out/$name" bs=1 seek=24 conv=notrunc status=none
