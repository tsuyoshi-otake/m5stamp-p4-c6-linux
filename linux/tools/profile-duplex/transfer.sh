#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Isolated bench WLAN only. One direction per invocation, no payload files.
set -eu
expected=e5b844cc57f57094ea4585e235f36c78c1cd222262bb89d53c94dcb4d6b3e55d
case "${1-}" in
	rx) [ "$#" -eq 1 ] || exit 2 ;;
	tx)
		# Only the lab AP subnet. No DNS or arbitrary nc arguments.
		[ "$#" -eq 2 ] || exit 2
		case "$2" in
			192.168.4.[1-9]|192.168.4.[12][0-9]|192.168.4.30) ;;
			*) exit 2 ;;
		esac ;;
	*) exit 2 ;;
esac
work=$(mktemp -d /tmp/duplex.XXXXXX) || exit 1
case "$work" in /tmp/duplex.??????) [ -d "$work" ] || exit 1 ;; *) exit 1 ;; esac
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
if [ "$1" = rx ]; then
	# Retain the first stage's status even on ash builds without pipefail.
	{ timeout 155 nc -l -p 5001 2>/dev/null && echo ok >"$work/sent"; } |
		sha256sum >"$work/digest"
	read -r hash rest <"$work/digest"
	echo "rx sha256=$hash"
	[ -f "$work/sent" ] && [ "$hash" = "$expected" ] || exit 1
else
	{ dd if=/dev/zero bs=1024 count=10240 2>/dev/null && echo ok >"$work/sent"; } |
		timeout 150 nc "$2" 5001 >/dev/null 2>&1
	[ -f "$work/sent" ] || exit 1
fi
echo "$1 done"
