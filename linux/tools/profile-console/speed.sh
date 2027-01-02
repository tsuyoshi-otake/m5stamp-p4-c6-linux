#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Output is first key to first stub output, CLOCK_MONOTONIC nanoseconds.
set -eu
unset CDPATH
here=$(cd "$(dirname "$0")" && pwd)
pkg=$here/../../buildroot-external/package
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
(
  cd "$tmp"
  cc -std=gnu11 -Os -D_GNU_SOURCE -Wall -Wextra -Werror \
     -I"$pkg/bootsyncd/src" -I"$pkg/lab-services/src" "$here/handoff.c" -o probe
  cc -std=gnu11 -Os -D_GNU_SOURCE -Wall -Wextra -Werror \
     '-DCONSOLE_SHELL="./probe"' "$pkg/respawn/src/console-wait.c" -o console-wait
  ./probe
)
