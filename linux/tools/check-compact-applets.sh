#!/bin/sh
# Device check. With no arguments use the installed applets. For RAM-only
# tests, pass an absolute path to a directory with all 23 applet links.
set -e
[ "$#" -le 1 ] || exit 2
if [ "$#" -eq 1 ]; then
	case "$1" in /*) ;; *) exit 2 ;; esac
	for app in cat cp dd echo head ln md5sum mktemp mv printf rm sha256sum \
		sleep tail tee tr uniq wc xxd yes cmp gzip gunzip; do
		[ -x "$1/$app" ] || { echo "missing $app" >&2; exit 1; }
	done
	PATH=$1:$PATH
	export PATH
fi

# Use the installed cleanup command even if the applet under test fails.
dir=$(mktemp -d /tmp/check-applets.XXXXXX)
case "$dir" in /tmp/check-applets.??????) ;; *) exit 1 ;; esac
trap '/bin/rm -rf "$dir"' EXIT
trap 'exit 1' HUP INT TERM
cd "$dir"

# Explicit paths exercise the external versions of the two shell builtins.
"${1:-/usr/bin}/printf" 'alpha\nalpha\nomega\n' > in
"${1:-/bin}/echo" omega > expected
cat in | uniq | tee out | tail -n 1 > last
cmp last expected
head -n 1 out | tr a-z A-Z > first
[ "$(cat first)" = ALPHA ]
[ "$(wc -c < in)" -eq 18 ]
cp in copy
mv copy moved
ln -s moved link
cmp link in
rm link moved
[ ! -e moved ] && [ ! -L link ] || exit 1
md5sum in > sums
md5sum -c sums >/dev/null
sha256sum in > sums
sha256sum -c sums >/dev/null
# A producer receiving SIGPIPE is expected here.
yes a | head -n 2 > pair
[ "$(wc -l < pair)" -eq 2 ]
sleep 0.01

set -o pipefail
dd if=/dev/zero bs=4096 count=24 > block 2>/dev/null
[ "$(wc -c < block)" -eq 98304 ]
gzip -c block | xxd -p | xxd -r -p | gunzip > decoded
cmp block decoded
rc=0
cmp -s in block || rc=$?
[ "$rc" -eq 1 ]
if printf 'invalid\n' | gunzip >/dev/null 2>&1; then exit 1; fi
echo "PASS: file and stream commands"
