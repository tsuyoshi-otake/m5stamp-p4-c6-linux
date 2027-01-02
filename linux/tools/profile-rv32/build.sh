#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
here=$(cd "$(dirname "$0")" && pwd)
pkg=$here/../../buildroot-external/package
src=$pkg/lab-services/src
common=$pkg/bootsyncd/src
flat=$here/../profile-config
out=${1:?output directory}
mkdir -p "$out"
sed -n '/^#define LOG_INPUT /p; /^static char host\[/p; /^static void digits(/,/^static int bind_log(/{ /^static int bind_log(/!p; }' \
	"$src/syslogd.c" >"$out/format.inc"
prefix=${CROSS_COMPILE:-riscv64-unknown-elf-}
compile() {
	outfile=$1
	shift
	"${prefix}gcc" -std=gnu11 -D_GNU_SOURCE -D__linux__ -D__unix__ -Os -Wall -Wextra -Werror \
		-march=rv32imac -mabi=ilp32 -mcmodel=medany -mno-relax -msmall-data-limit=0 -fPIC \
		-ffunction-sections -fdata-sections -isystem "$UC_HEADERS" -isystem "$UC_UAPI" \
		-nostdlib -fno-stack-protector -DBOOTSYNC_RV32 -ffreestanding -fstack-usage \
		-I"$src" -I"$common" -DDHCP_SUM_IMPL="$n" \
		-Wl,-T"$flat/uc.ld",--emit-relocs,--gc-sections "$common/start.S" "$@" \
		-L"$UC_LIB" -Wl,--start-group -lc -lgcc -Wl,--end-group -o "$out/$outfile.elf"
	python3 "$flat/pack.py" "$out/$outfile.elf" "$out/$outfile"
	printf '\000\000\100\000' | dd of="$out/$outfile" bs=1 seek=24 conv=notrunc status=none
}
for n in 0 1 2; do
	compile client$n "$src/udhcpc.c"
	compile bench$n -Wno-unused-function -DTIMING -I"$out" "$here/bench.c"
	"${prefix}objdump" -d "$out/client$n.elf" > "$out/client$n.asm"
	count=$(grep -c '[[:space:]]rev8[[:space:]]' "$out/client$n.asm" || true)
	echo "mode $n rev8 $count"
	case "$n:$count" in 2:0) exit 1 ;; 0:0|1:0|2:*) ;; *) exit 1 ;; esac
done
