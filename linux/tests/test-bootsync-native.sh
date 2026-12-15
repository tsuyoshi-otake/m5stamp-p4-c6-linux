#!/bin/sh
# The native daemon needs a host C compiler, no cross-toolchain or board.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../buildroot-external/package/bootsyncd/src
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
flags="-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os"
cc=${CC:-cc}
"$cc" $flags "$src/bootsyncd.c" "$src/network.c" -o daemon
"$cc" $flags '-DROOT=".bootsync-network-test"' "$here/test-bootsync-network.c" "$src/network.c" -o network
"$cc" $flags "$here/test-bootsync-drive.c" -o drive
mkdir -p board/run board/tmp board/usr/sbin board/sys/class/udc \
	board/sys/module/usb_f_mass_storage/parameters udc-device/udc/u/gadget/lun0
"$cc" $flags "$src/txpower.c" -o txpower
"$cc" $flags "$here/test-link-txpower.c" -o link-test
./link-test
./network
./drive
