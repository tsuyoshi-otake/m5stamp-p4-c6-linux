#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Validate the saved measurements and make sure bad captures are rejected.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
report=$linux/tools/profile-sysinfo/report.py
sample=$linux/tests/sysinfo/samples.txt
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 "$report" "$sample" >/dev/null
reject() {
	sed "$1" "$sample" > "$tmp/invalid"
	if python3 "$report" "$tmp/invalid" >/dev/null 2>&1; then
		echo "invalid measurement accepted ($1)" >&2
		exit 1
	fi
}
reject '/^SI time 1 2 /d'
reject '/^SI pool 1 /s/ 0 0 0 1$/ 0 0 1 1/'
reject '/^SI pool 2 /s/ 36864 / 69632 /'
reject '/^SI pool 1 /s/ 1 0 0 0 1$/ 2 0 0 0 1/'
reject '/^POOL zbb /d'
reject '/^MB_DONE/d'
echo 'PASS: sysinfo profile integrity, thresholds and completeness'
