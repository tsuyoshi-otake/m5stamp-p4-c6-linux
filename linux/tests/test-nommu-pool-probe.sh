#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
unset CDPATH
linux=$(cd "$(dirname "$0")/.." && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
src=$linux/tools/profile-pool
for file in probe test; do
    "${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Os -Wall -Wextra -Werror \
        -I"$linux/buildroot-external/package/bootsyncd/src" "$src/$file.c" -o "$out/$file"
done
if ! "$out/test" >"$out/raw" 2>"$out/log"; then
    cat "$out/log" >&2
    exit 1
fi
grep -q '^pool map 2 total=10485760 used=1544192 ' "$out/raw"
test "$(grep -c '^pool complete 80 ' "$out/raw")" = 1
test "$(grep -c '^pool complete 1800 ' "$out/raw")" = 1
echo 'PASS: 40 host mmaps, guarded stops, cleanup and 1800 simulated watch intervals'
sample=$linux/tests/nommu-pool/exercise.txt
python3 -B "$src/verify.py" "$sample"
for fault in '3d' '3s/fallback=0/fallback=1/' '4s/used=[0-9]*/used=700416/' '10s/largest_free=[0-9]*/largest_free=2097152/'; do
    sed "$fault" "$sample" > "$out/bad"
    if python3 -B "$src/verify.py" "$out/bad" >/dev/null 2>&1; then
        echo "accepted corrupt sample $fault" >&2
        exit 1
    fi
done
