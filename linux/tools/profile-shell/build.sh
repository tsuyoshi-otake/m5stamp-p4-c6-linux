#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Reproduce the experimental bFLT files independently of a full Buildroot.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../buildroot-external/package/respawn/src
out=${1:?supply a scratch output directory}
: "${UAPI:?path to Linux headers with linux/, asm-generic/ and RISC-V asm/}"
mkdir -p "$out"
cc=${CROSS_COMPILE:-riscv64-unknown-elf-}gcc
link() {
	name=$1
	shift
	"$cc" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os -I"$src/m5sh" \
		-mabi=ilp32 -march=rv32imac -mcmodel=medany -mno-relax -msmall-data-limit=0 \
		-ffreestanding -fno-stack-protector -fno-builtin -fno-pic -fno-pie -DM5_RV32 \
		-ffunction-sections -fdata-sections -isystem "${UAPI_ARCH:-$UAPI}" -isystem "$UAPI" \
		-nostdlib -Wl,-T"$here/flat.ld",--emit-relocs,--gc-sections "$@" -lgcc -o "$out/$name.elf"
	python3 "$here/pack.py" "$out/$name.elf" "$out/$name"
}
for mode in 0 1 2; do
	link "m5sh$mode" -DSH_P4_BITS=$mode "$src/respawn-start.S" "$src"/m5sh/*.c
	link "lex$mode" -DSH_P4_BITS=$mode "$src/respawn-start.S" "$src/m5sh/rv.c" \
		"$src/m5sh/parse.c" "$here/lexer.c"
done
link console-wait -DCONSOLE_RV32 "$src/console-start.S" "$src/console-wait.c"
link console-bench -DCONSOLE_RV32 -DM5SH_BENCH "$src/console-start.S" "$src/console-wait.c"
link bench "$src/respawn-start.S" "$src/m5sh/rv.c" "$here/bench.c"
