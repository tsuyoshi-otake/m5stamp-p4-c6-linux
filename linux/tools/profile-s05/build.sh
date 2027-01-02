#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Emulator harness only. Buildroot uses its own elf2flt in M3-lab.
set -eu
unset CDPATH
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../buildroot-external/package/lab-services/src/s05
flat=$here/../profile-config
out=${1:?output directory}
: "${UC_HEADERS:?target headers}" "${UC_LIB:?uClibc library directory}" "${UC_UAPI:?Linux UAPI headers}"
mkdir -p "$out"
prefix=${CROSS_COMPILE:-riscv64-unknown-elf-}
tab5=0

build() {
	name=$1
	shift
	"${prefix}gcc" -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
		-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
		-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
		-nostdlib -fno-stack-protector -DM5_TAB5="$tab5" \
		-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections "$UC_LIB/crt1.o" "$@" \
		-L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group -o "$out/$name.elf"
	python3 "$flat/pack.py" "$out/$name.elf" "$out/$name"
}
build plain "$src"/*.c
build c -DS05_PROBE "$src"/*.c
build zbs -DS05_PROBE -DS05_ZBS=1 "$src"/*.c
build bits -DS05_ZBS=1 -I"$src" "$here/test-bits.c"
build probe "$here/probe.c"
for mode in c zbs; do
	"${prefix}objdump" -d "$out/$mode.elf" > "$out/$mode.asm"
	for insn in bext bset; do
		count=$(grep -c "[[:space:]]$insn[[:space:]]" "$out/$mode.asm" || true)
		printf '%s %s %d\n' "$mode" "$insn" "$count"
		case "$mode:$count" in c:0) ;; c:*|zbs:0) exit 1 ;; esac
	done
done
