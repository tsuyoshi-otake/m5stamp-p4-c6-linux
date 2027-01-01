#!/bin/sh
# Test the save worker's batch validation without mounting a drive.
set -eu
daemon=$(dirname "$0")/../m3-lab/rootfs-overlay/usr/sbin/bootsyncd
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
MNT_POINT="$d/drive with spaces"
STAGE="$d/staging area"
live="$d/live"
mkdir "$MNT_POINT" "$live"
sed -n '/^stage_files()/,/^}/p' "$daemon" |
	sed 's|/tmp/\$name|$live/$name|g' > "$d/lib"
if grep -q '/tmp/' "$d/lib"; then echo "unmocked /tmp path" >&2; exit 1; fi
. "$d/lib"
log() { echo "$*" >> "$d/messages"; }

# Record the batch sizes even if a command moves into a subshell.
wc() {
	printf 'wc(%s)' "$(($# - 1))" >> "$d/calls"
	case "$fault" in
		refused) return 127 ;;
		failed) command wc "$@"; return 1 ;;
		partial) command wc -c "$2" ;;
		no-newline) printf '1 %s' "$2" ;;
		wrong-path) printf '1 %s.other\n' "$2" ;;
		invalid) printf 'invalid %s\n' "$2" ;;
		negative) printf '%s %s\n' -1 "$2" ;;
		overflow) printf '4294967297 %s\n' "$2" ;;
		*) command wc "$@" ;;
	esac
}
cp() {
	printf 'cp(%s)' "$(($# - 2))" >> "$d/calls"
	case "$fault" in
		cp-refused) return 126 ;;
		cp-partial) command cp -f "$2" "$STAGE/"; return 1 ;;
		*) command cp "$@" ;;
	esac
}

check() { # case, result, expected calls, optional fault
	rm -rf "$STAGE"
	: > "$d/calls"
	: > "$d/messages"
	fault=${4:-}
	result=accept
	stage_files || result=reject
	calls=$(cat "$d/calls")
	if [ "$result" != "$2" ] || [ "$calls" != "$3" ]; then
		echo "FAIL: $1 got $result '$calls', expected $2 '$3'" >&2
		cat "$d/messages" >&2
		exit 1
	fi
}

echo ignore > "$MNT_POINT/other.txt"
check 'absent config restores defaults' accept ''
test -f "$STAGE/config.txt"
test ! -s "$STAGE/config.txt"
test ! -e "$STAGE/other.txt"
for name in wpa_supplicant.conf credentials.txt; do
	echo existing > "$live/$name"
	check "missing $name" reject ''
	rm "$live/$name"
done
mkdir "$MNT_POINT/authorized_keys"
check 'non-regular file' reject ''
rmdir "$MNT_POINT/authorized_keys"

: > "$MNT_POINT/config.txt"
check 'empty config' accept 'wc(1)cp(1)'
test -f "$STAGE/config.txt"
test ! -s "$STAGE/config.txt"
printf x > "$MNT_POINT/config.txt"
check 'one byte' accept 'wc(1)cp(1)'
cmp "$MNT_POINT/config.txt" "$STAGE/config.txt"
for problem in refused failed no-newline wrong-path invalid negative overflow; do
	check "wc $problem" reject 'wc(1)' "$problem"
	test ! -e "$STAGE/config.txt"
done
check 'copy refused' reject 'wc(1)cp(1)' cp-refused

others='wpa_supplicant.conf credentials.txt authorized_keys root_authorized_keys ble-bonds.dat'
for name in $others; do
	: > "$MNT_POINT/$name"
	check "empty $name" reject 'wc(2)'
	rm "$MNT_POINT/$name"
done
for name in $others; do
	printf '%s\n' "$name" > "$MNT_POINT/$name"
done
dd if=/dev/zero of="$MNT_POINT/ble-bonds.dat" bs=65536 count=1 2>/dev/null
check 'all six including 65536 bytes' accept 'wc(6)cp(6)'
for name in config.txt $others; do
	cmp "$MNT_POINT/$name" "$STAGE/$name"
done
check 'incomplete count list' reject 'wc(6)' partial
check 'partial copy' reject 'wc(6)cp(6)' cp-partial
printf x >> "$MNT_POINT/ble-bonds.dat"
check 'last file has 65537 bytes' reject 'wc(6)'
test ! -e "$STAGE/wpa_supplicant.conf"
echo 'PASS: batched drive imports validate all files before copying'
