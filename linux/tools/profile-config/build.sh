#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Standalone guest build. The shipping M3-lab path uses Buildroot + elf2flt.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
shprobe=$here/../profile-shell
pkg=$here/../../buildroot-external/package
rv=$pkg/respawn/src
src=$pkg/lab-services/src/m5-config
out=${1:?output directory}
: "${UAPI:?Linux UAPI include root}" "${UC_HEADERS:?uClibc target headers}" "${UC_LIB:?uClibc target library directory}"
tab5=0
mkdir -p "$out"
cc=${CROSS_COMPILE:-riscv64-unknown-elf-}gcc
link() {
	name=$1
	shift
	"$cc" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os -march=rv32imac \
		-mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 \
		-ffunction-sections -fdata-sections -fno-stack-protector -nostdlib \
		-Wl,--emit-relocs,--gc-sections -DM5_TAB5="$tab5" "$@" -o "$out/$name.elf"
}
reader() {
	link "$1" -DM5_RV32 -DCFG_RAW -DM5_NO_SPAWN -DCFG_ZBS="$2" \
		-ffreestanding -fno-builtin -fno-pic -fno-pie -fno-jump-tables -I"$rv/m5sh" \
		-isystem "${UAPI_ARCH:-$UAPI}" -isystem "$UAPI" -Wl,-T"$shprobe/flat.ld" \
		"$rv/respawn-start.S" "$rv/m5sh/rv.c" "$src/cli.c" "$src/config.c" -lgcc
	python3 "$shprobe/pack.py" "$out/$1.elf" "$out/$1"
}
helper() {
	name=$1
	shift
	link "$name" -D__linux__ -D__unix__ -fPIC -isystem "$UC_HEADERS" \
		-isystem "${UC_UAPI:-$UAPI}" -Wl,-T"$here/uc.ld" "$UC_LIB/crt1.o" \
		"$@" -L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group
	python3 "$here/pack.py" "$out/$name.elf" "$out/$name"
}
sh "$shprobe/build.sh" "$out"
cp "$out/m5sh2" "$out/m5sh"
reader m5-config-cli 0
reader zbs 1
helper m5-config-write "$src/config.c" "$src"/write*.c
helper m5-config-menu "$src/config.c" "$src"/menu*.c "$src"/ui*.c
helper bench "$here/bench.c"
