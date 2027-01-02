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
export NOMMU_POOL_BESTFIT=1 NOMMU_USER_RESERVE=1 NOMMU_SYSTEM_MARK=1
export P4_KERNEL_LAB=$variant
[[ $variant != baseline ]] || unset P4_KERNEL_LAB
bash build-c68.sh --vendor "$out" --profile m3-lab
