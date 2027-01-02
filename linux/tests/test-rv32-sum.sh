#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for n in 0 1; do
	cc -Os -Wall -Wextra -Werror -Wno-unused-function -DDHCP_SUM_IMPL=$n \
		-Ibuildroot-external/package/lab-services/src tools/profile-rv32/bench.c -o "$tmp/check"
	"$tmp/check"
done
python3 tools/profile-rv32/report.py tests/rv32/samples.txt
python3 tools/profile-rv32/report.py tests/rv32/boundary.txt
