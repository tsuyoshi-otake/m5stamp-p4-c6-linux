#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
here=$(cd "$(dirname "$0")" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
pkg=$here/../buildroot-external/package
"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os \
	-I"$pkg/lab-services/src" -I"$pkg/bootsyncd/src" \
	"$here/native-udhcpc.c" -o "$d/client"
cat >"$d/hook" <<'HOOK'
#!/bin/sh
set -eu
test "$interface" = wlan0
case "$1" in
	bound|renew) test "$ip" = 192.0.2.2 && test "$dns" = '192.0.2.10 192.0.2.11' || exit 1 ;;
	*) test -z "${ip:-}" ;;
esac
printf '%s ' "$1" >> events
if [ -f "fail-$1" ]; then rm "fail-$1"; exit 1; fi
HOOK
chmod 755 "$d/hook"
cd "$d"
check() {
	: >events
	timeout 5 ./client "$1" "$d/hook"
	test "$(cat events)" = "$2 "
}
check 1 'deconfig bound'
check 2 'deconfig leasefail'
check 3 'deconfig bound deconfig'
check 4 'deconfig nak'
check 5 'deconfig bound renew deconfig bound'
touch fail-bound
check 6 'deconfig bound deconfig bound'
touch fail-deconfig
check 7 'deconfig deconfig bound'
touch fail-bound
check 8 'deconfig bound deconfig'
echo 'PASS: DHCPv4 packets, options, DORA, renew, rebind, expiry, NAK and signals'
