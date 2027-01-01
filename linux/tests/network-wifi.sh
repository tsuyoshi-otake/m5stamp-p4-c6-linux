#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Start each group in a fresh, private tree. Hardware calls are stubs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
sh "$here/network-host.sh" "$d" wifi
(cd "$d" && ./wifi "$1")
