#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The fixture directory is both the task's working directory and the
# compile-time root for every absolute target path in S40network.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../buildroot-external/package/bootsyncd/src
net=$src/net
d=$(cd "$1" && pwd)
target=$2
shift 2
case "$target" in
	wifi)
		set -- "$here/test-wifi-native.c"
		;;
	profile)
		set -- "$here/../tools/profile-network-config.c" "$net/io.c" "$net/config.c"
		;;
	settings)
		set -- "$here/network-settings.c" "$net/io.c" "$net/config.c"
		;;
	radio)
		set -- "$d/radio-main.c" "$net/io.c" "$net/config.c" "$net/radio.c"
		;;
	minimal)
		set -- -DNET_MINIMAL "$net/boot.c" "$net/io.c" "$src/../../network-minimal/src/minimal.c"
		;;
	network)
		set -- "$net"/*.c "$src/c6-rebind.c"
		;;
	*) exit 2 ;;
esac
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os -DNET_TEST \
	-DROOT="\"$d\"" -I"$net" -I"$src" "$@" -o "$d/$target"
