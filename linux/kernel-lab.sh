#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Use a different output and boot shim per variant. No flashing or packaging.
set -euo pipefail
cd "$(dirname "$0")"
variant=${1:?usage: bash kernel-lab.sh variant absolute-output-parent}
base=${2:?absolute output parent required}
[[ "$base" == /* && "$variant" =~ ^[a-z0-9,-]+$ ]] || exit 2
out=$base/$variant
mkdir -p "$out"
export ES_BOARD=stamp-p4
export NOMMU_POOL_BESTFIT=1 NOMMU_USER_RESERVE=1 NOMMU_SYSTEM_MARK=1
export P4_KERNEL_LAB=$variant
[[ $variant != baseline ]] || unset P4_KERNEL_LAB
if [[ ",$variant," == *,exports,* ]]; then
	nm=$base/baseline/buildroot/host/bin/riscv32-buildroot-linux-uclibc-nm
	keep=$(python3 tools/kernel-exports.py "$base/baseline/buildroot/target/lib/modules" "$out" --nm "$nm")
	export P4_KEEP_SYMBOLS=$keep
fi
bash build-c68.sh --vendor "$out" --profile m3-lab
if [[ ",$variant," == *,exports,* ]]; then
	python3 tools/kernel-exports.py "$out/buildroot/target/lib/modules" "$keep" --nm "$nm" \
		--verify "$out/buildroot/build/linux-custom/Module.symvers"
fi
