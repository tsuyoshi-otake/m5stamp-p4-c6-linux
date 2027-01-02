#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test with a private ROOT. Never call the host executable's start path.
set -eu
unset CDPATH PYTHONOPTIMIZE
tab5=0
linux=$(cd "$(dirname "$0")/.." && pwd)
src=$linux/buildroot-external/package/lab-services/src/s05
tests=$linux/tests/s05
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
trap 'exit 130' HUP INT TERM

"${HOSTCC:-cc}" -D_GNU_SOURCE -D_FORTIFY_SOURCE=3 -DM5_TAB5="$tab5" -std=gnu11 -Os \
	-Wall -Wextra -Werror "$src"/*.c -o "$build/s05"
status=0
"$build/s05" invalid 2>"$build/error" || status=$?
test "$status" = 1
grep -q '^Usage: .* start$' "$build/error"
for t in stage drive classify flow; do
	python3 "$tests/test-$t.py" "$src"
done
for t in board auth; do
	python3 "$tests/test-$t.py" "$src" "$tab5"
done

# Exercise the actual installer on a mock target after the shell overlay.
TARGET_DIR=$build/target
mkdir -p "$TARGET_DIR/usr/lib/board" "$TARGET_DIR/etc/init.d"
cp "$build/s05" "$TARGET_DIR/usr/lib/board/s05tmpfs"
cp "$linux/m3-lab/rootfs-overlay/etc/init.d/S05tmpfs" "$TARGET_DIR/etc/init.d/"
sed -n '/^test -x .*board\/s05tmpfs"/,/^ln -sf .*S05tmpfs"/p' "$linux/m3-lab/post-build.sh" > "$build/install"
export TARGET_DIR
sh -e "$build/install"
test "$(readlink "$TARGET_DIR/etc/init.d/S05tmpfs")" = ../../usr/lib/board/s05tmpfs
test -x "$TARGET_DIR/etc/init.d/S05tmpfs"
# Reject incomplete or mixed measurement sets before publishing the tables.
python3 "$linux/tools/profile-s05/report.py" stamp "$tests/samples.txt" > "$build/result"
sed '1d' "$tests/samples.txt" > "$build/short"
if python3 "$linux/tools/profile-s05/report.py" stamp "$build/short" 2>/dev/null; then
	echo 'Missing profile accepted' >&2
	exit 1
fi
echo 'PASS native S05tmpfs'
