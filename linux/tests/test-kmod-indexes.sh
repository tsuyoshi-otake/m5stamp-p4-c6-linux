#!/bin/sh
set -eu
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
TARGET_DIR=$dir
sed -n '/^trim_kmod_indexes() {$/,/^}$/p' linux/m3-lab/post-build.sh > "$dir/fn"
. "$dir/fn"
m=$dir/lib/modules/7
mkdir -p "$m" "$dir/sbin" "$dir/usr/lib"
touch "$m/modules.dep" "$m/modules.builtin.alias.bin" "$m/driver.ko" "$m/modules.builtin.modinfo"
ln -s ../bin/kmod "$dir/sbin/modprobe"
trim_kmod_indexes
test -e "$m/modules.builtin.alias.bin"
ln -sfn ../bin/busybox "$dir/sbin/modprobe"
touch "$dir/usr/lib/libkmod.so.2"
trim_kmod_indexes
test -e "$m/modules.builtin.alias.bin"
rm "$dir/usr/lib/libkmod.so.2"
trim_kmod_indexes
test ! -e "$m/modules.builtin.alias.bin"
test -e "$m/modules.dep"
test -e "$m/driver.ko"
test -e "$m/modules.builtin.modinfo"
