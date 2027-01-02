#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir -p "$t"/out "$t"/br/package/dropbear "$t"/ext/package/board-profiles "$t"/patch
touch "$t"/out/.config "$t"/header
sed -n '/^declare -A lab_keys=/,/^}/p' build-m1.sh > "$t/functions"
sed -n '/^for name in .*lab_keys/,/^done/p' build-m1.sh > "$t/success"
cat > "$t/run" <<'BASH'
set -euo pipefail
t=$1
script_dir=$PWD
br_output=$t/out
buildroot_for_make=$t/br
global_patch_stage=$t/patch
external_root=$t/ext
lab_profile=$2
make_args=()
make() { echo "$@" >> "$t/make"; }
. "$t/functions"
refresh_lab_package dropbear "$t/header"
if [[ $3 == ok ]]; then . "$t/success"; fi
BASH
trial() {
	bash "$t/run" "$t" "$1" "$2"
	test "$(grep -c '^dropbear-dirclean$' "$t/make")" -eq "$3"
}
export P4_PACKAGE_REUSE=1
trial true ok 1
trial true ok 1
echo test >>"$t/header"
trial true fail 2
: > "$t/header"
trial true ok 3
echo x >"$t/patch/test.patch"
trial true ok 4
echo y >"$t/br/package/dropbear/dropbear.mk"
trial true ok 5
P4_SPLIT_SSH=1 trial true ok 6
trial true ok 7
echo config >> "$t/out/.config"
trial true ok 8
trial false ok 9
trial true ok 10
unset P4_PACKAGE_REUSE
trial true ok 11
trial true ok 12
echo 'PASS package cache invalidation, profiles, failed build and default refresh'
