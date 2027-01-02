#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
out=${1:?absolute kernel lab output parent}
for v in baseline bfq kyber both; do
	bash "$(dirname "$0")/../kernel-lab.sh" "$v" "$out"
done
printf 'variant\tImage(bytes)\tbfq(symbol bytes)\tkyber(symbol bytes)\n'
for v in baseline bfq kyber both; do
	dir=$out/$v/profile
	printf '%s\t%s\t' "$v" "$(cat "$dir/image.bytes")"
	awk '$2=="bfq"{b=$3} $2=="kyber"{k=$3} END{print b+0 "\t" k+0}' "$dir/kernel.txt"
done
