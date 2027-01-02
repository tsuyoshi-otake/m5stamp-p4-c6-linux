#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Use a different output and boot shim per variant. No flashing or packaging.
set -euo pipefail
cd "$(dirname "$0")"
variant=${1:?usage: bash kernel-lab.sh variant absolute-output-parent}
base=${2:?absolute output parent required}
[[ "$base" == /* && "$variant" =~ ^[a-z0-9,-]+$ ]] || exit 2
out=$base/${variant//,/_}
mkdir -p "$out"
export ES_BOARD=stamp-p4
export NOMMU_POOL_BESTFIT=1 NOMMU_USER_RESERVE=1 NOMMU_SYSTEM_MARK=1
unset P4_KERNEL_TRIM P4_KERNEL_LAB
case "$variant" in
	baseline) ;;
	bfq|kyber|both) export P4_KERNEL_TRIM=$variant ;;
	bfq,*|kyber,*|both,*)
		export P4_KERNEL_TRIM=${variant%%,*}
		export P4_KERNEL_LAB=${variant#*,}
		[[ -n "$P4_KERNEL_LAB" ]] || exit 2 ;;
	*) export P4_KERNEL_LAB=$variant ;;
esac
if [[ ",$variant," == *,exports,* ]]; then
	# Use imports from the same driver, allocator and diagnostics options.
	# Removing only "exports" keeps the reference deterministic.
	ref=,${variant},
	ref=${ref/,exports,/,}
	ref=${ref#,}
	ref=${ref%,}
	ref=${ref:-baseline}
	source_build=$base/${ref//,/_}/buildroot
	if [[ ! -f "$source_build/build/linux-custom/Module.symvers" ]]; then
		echo "Build the matching untrimmed kernel first: $ref" >&2
		exit 1
	fi
	nm=$source_build/host/bin/riscv32-buildroot-linux-uclibc-nm
	keep=$(python3 tools/kernel-exports.py "$source_build/target/lib/modules" "$out" --nm "$nm")
	python3 tools/kernel-exports.py "$source_build/target/lib/modules" "$keep" --nm "$nm" \
		--verify "$source_build/build/linux-custom/Module.symvers"
	export P4_KEEP_SYMBOLS=$keep
fi
bash build-c68.sh --vendor "$out" --profile m3-lab
if [[ ",$variant," == *,exports,* ]]; then
	python3 tools/kernel-exports.py "$out/buildroot/target/lib/modules" "$keep" --nm "$nm" \
		--verify "$out/buildroot/build/linux-custom/Module.symvers"
fi
build=$out/buildroot
export CROSS_COMPILE=$build/host/bin/riscv32-buildroot-linux-uclibc-
mkdir -p "$out/profile"
cp "$build/build/linux-custom/.config" "$out/profile/kernel.config"
cp "$build/build/linux-custom/vmlinux" "$out/profile/"
python3 tools/profile-kernel.py "$out/profile" "$build/target" > "$out/profile/kernel.txt"
wc -c < "$build/build/linux-custom/arch/riscv/boot/Image" > "$out/profile/image.bytes"
