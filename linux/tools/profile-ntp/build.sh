#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build probes for disposable P4 guests. Production uses Buildroot.
set -eu
unset CDPATH
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
pkg=linux/buildroot-external/package
src=$root/$pkg/bootsyncd/src
flat=$here/../profile-config
out=${1:?output directory}
: "${UC_HEADERS:?target headers}" "${UC_LIB:?uClibc directory}" "${UC_UAPI:?Linux UAPI}"
cc=${CROSS_COMPILE:-riscv64-unknown-elf-}gcc
mkdir -p "$out"
build() {
	name=$1
	stack=$2
	shift 2
	"$cc" -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
		-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
		-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
		-nostdlib -fno-stack-protector -I"$src" \
		-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections,-Map="$out/$name.map" \
		"$@" -L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group -o "$out/$name.elf"
	python3 "$flat/pack.py" "$out/$name.elf" "$out/$name"
	if [ "$stack" = 16 ]; then
		printf '\000\000\100\000' | dd of="$out/$name" bs=1 seek=24 conv=notrunc status=none
	fi
}

build ntp-once 32 "$UC_LIB/crt1.o" "$src/ntp-once.c"
build ntp-bench 16 -DNTP_GUEST_TEST "$UC_LIB/crt1.o" "$here/ntp-bench.c"
build network-init 32 "$UC_LIB/crt1.o" "$src"/net/*.c "$src/c6-rebind.c"
build wifi-old 32 -DNTP_NATIVE=0 "$UC_LIB/crt1.o" "$src"/net/*.c "$src/c6-rebind.c"
