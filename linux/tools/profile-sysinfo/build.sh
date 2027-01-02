#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Emulator harness only. M3-lab uses Buildroot's own elf2flt.
set -eu
unset CDPATH
here=$(cd "$(dirname "$0")" && pwd)
pkg=$here/../../buildroot-external/package
src=$pkg/lab-services/src/sysinfo
rv=$pkg/respawn/src
shprobe=$here/../profile-shell
flat=$here/../profile-config
out=${1:?output directory}
: "${UAPI:?Linux headers}" "${UAPI_ARCH:?Linux arch headers}"
: "${UC_HEADERS:?target headers}" "${UC_LIB:?uClibc library directory}" "${UC_UAPI:?uClibc Linux headers}"
mkdir -p "$out"
prefix=${CROSS_COMPILE:-riscv64-unknown-elf-}

raw() {
	name=$1
	shift
	"${prefix}gcc" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os \
		-mabi=ilp32 -march=rv32imac -mcmodel=medany -mno-relax -msmall-data-limit=0 \
		-ffreestanding -fno-stack-protector -fno-builtin -fno-pic -fno-pie -DM5_RV32 \
		-ffunction-sections -fdata-sections -isystem "$UAPI_ARCH" -isystem "$UAPI" \
		-DM5_NO_SPAWN -fno-jump-tables -nostdlib -I"$src" \
		-Wl,-T"$shprobe/flat.ld",--emit-relocs,--gc-sections "$rv/respawn-start.S" \
		"$@" -lgcc -o "$out/$name.elf"
	python3 "$shprobe/pack.py" "$out/$name.elf" "$out/$name"
}

raw sysinfo "$src"/*.c
raw zbb -DINFO_ZBB=1 "$src"/*.c
raw scan -DINFO_ZBB=1 "$here/scan-test.c"
for mode in sysinfo zbb; do
	"${prefix}objdump" -d "$out/$mode.elf" > "$out/$mode.asm"
	for insn in 'orc[.]b' ctz; do
		count=$(grep -c "[[:space:]]${insn}[[:space:]]" "$out/$mode.asm" || true)
		printf '%s %s %d\n' "$mode" "$insn" "$count"
		case "$mode:$count" in sysinfo:0) ;; sysinfo:*|zbb:0) exit 1 ;; esac
	done
done

# Only the benchmark runner needs libc, for wait4 and process accounting.
"${prefix}gcc" -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
	-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
	-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
	-nostdlib -fno-stack-protector \
	-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections "$UC_LIB/crt1.o" "$here/bench.c" \
	-L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group -o "$out/bench.elf"
python3 "$flat/pack.py" "$out/bench.elf" "$out/bench"
