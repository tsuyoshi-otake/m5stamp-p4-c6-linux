#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Compare PID 1 under the same cross-compiler and test linker.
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
git -C "$root" show "68764bdc422cfb3dc7e1c9b87bad39da7b13dc96:$pkg/lab-services/src/init.c" > "$out/old.c"
for name in old new; do
	path=$root/$pkg/lab-services/src/init.c
	if [ "$name" = old ]; then path=$out/old.c; fi
	"${prefix}gcc" -fstack-usage -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
		-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
		-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
		-nostdlib -fno-stack-protector -DBOOTSYNC_RV32 -ffreestanding -I"$src" \
		-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections "$src/start.S" "$path" \
		-L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group -o "$out/$name.elf"
	python3 "$flat/pack.py" "$out/$name.elf" "$out/$name"
	printf '\000\000\100\000' | dd of="$out/$name" bs=1 seek=24 conv=notrunc status=none
done
