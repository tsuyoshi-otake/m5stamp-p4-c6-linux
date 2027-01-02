#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?output}
mkdir -p "$out"
src=$here/../../buildroot-external/package/respawn/src
flat=$here/../profile-shell
prefix=${CROSS_COMPILE:-riscv64-unknown-elf-}
python3 - "$here/../../tests/test-reserve-fast.py" "$out" <<'PY'
import runpy, sys
from pathlib import Path
d = runpy.run_path(sys.argv[1])
Path(sys.argv[2], 'gate.h').write_text('#if MODE == 1\n'+d['gate']+'\n#elif MODE == 2\n'+d['bits']+'\n#endif\n')
PY
for n in 0 1 2; do
	"${prefix}gcc" -std=gnu11 -Os -Wall -Wextra -Werror -I"$src/m5sh" -I"$out" \
		-mabi=ilp32 -march="${ISA:-rv32imac_zbb}" -mcmodel=medany -mno-relax -msmall-data-limit=0 \
		-ffreestanding -fno-stack-protector -fno-builtin -fno-pic -fno-pie -DM5_RV32 -DM5_NO_SPAWN -DMODE="$n" \
		-ffunction-sections -fdata-sections -isystem "${UAPI_ARCH:-$UAPI}" -isystem "$UAPI" \
		-nostdlib -Wl,-T"$flat/flat.ld",--emit-relocs,--gc-sections "$src/respawn-start.S" \
		"$src/m5sh/rv.c" "$here/bench.c" -lgcc -o "$out/bench$n.elf"
	python3 "$flat/pack.py" "$out/bench$n.elf" "$out/bench$n"
done
