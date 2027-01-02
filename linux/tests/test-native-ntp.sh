#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../buildroot-external/package/bootsyncd/src
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Os -Wall -Wextra -Werror \
	-I"$src" "$here/test-ntp.c" -o "$d/check"
"$d/check"
# Ensure the build-time BusyBox comparison path still works as well.
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Os -Wall -Wextra -Werror -DNTP_NATIVE=0 \
	-DNET_TEST -DTAB5 -DROOT="\"$d\"" -I"$src/net" -I"$src" "$here/test-wifi-native.c" -o "$d/legacy"
"$d/legacy" settings
