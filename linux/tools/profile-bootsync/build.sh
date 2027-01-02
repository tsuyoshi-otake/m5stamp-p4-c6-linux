#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Disposable guest builds only. The product uses Buildroot and elf2flt.
set -eu
unset CDPATH
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
base=0c3f7d26008ac05298810bd190a61d9215bf9805
dir=linux/buildroot-external/package/bootsyncd/src
flat=$here/../profile-config
out=${1:?output directory}
: "${UC_HEADERS:?target headers}" "${UC_LIB:?uClibc directory}" "${UC_UAPI:?Linux UAPI}"
prefix=${CROSS_COMPILE:-riscv64-unknown-elf-}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$out"
for file in bootsyncd.c network.c network.h watch-io.h start.S; do
	git -C "$root" show "$base:$dir/$file" > "$tmp/$file"
done

build() {
	name=$1
	src=$2
	shift 2
	"${prefix}gcc" -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
		-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
		-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
		-nostdlib -fno-stack-protector -DBOOTSYNC_RV32 -ffreestanding \
		-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections "$src/start.S" "$src/bootsyncd.c" \
		"$src/network.c" "$@" -L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group \
		-o "$out/$name.elf"
	python3 "$flat/pack.py" "$out/$name.elf" "$out/$name"
	# Same 16 KiB stack as post-build.sh.
	printf '\000\000\100\000' | dd of="$out/$name" bs=1 seek=24 conv=notrunc status=none
}

build old "$tmp"
build check-old "$tmp" '-DROOT="/tmp/board"'
sed -i '/^static volatile sig_atomic_t stopping;/i #include "count.h"
	/if (stopping) break;/a\		count_wait();' "$tmp/bootsyncd.c"
build old-count "$tmp" -I"$here"
build new "$root/$dir"
build new-count "$root/$dir" -I"$here" -DBOOTSYNC_COUNT
build zbb "$root/$dir" -DBOOTSYNC_ZBB=1
build check-new "$root/$dir" '-DROOT="/tmp/board"'
build check-zbb "$root/$dir" '-DROOT="/tmp/board"' -DBOOTSYNC_ZBB=1
for version in new zbb; do
	"${prefix}objdump" -d "$out/$version.elf" > "$out/$version.asm"
	n=$(grep -c '[[:space:]]minu[[:space:]]' "$out/$version.asm" || true)
	echo "$version minu $n"
	case "$version:$n" in new:0) ;; new:*|zbb:0) exit 1 ;; esac
done
