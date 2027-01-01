#!/bin/sh
# The drive parser is shared by early boot, the save worker and autorun.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
. "$(dirname "$0")/../m3-lab/rootfs-overlay/usr/lib/board/autorun.sh"

check() {
	autorun_config "$d/config"
	if [ "$AUTORUN_MODE:$AUTORUN_RESTART" != "$1" ]; then
		echo "FAIL: $2 produced $AUTORUN_MODE:$AUTORUN_RESTART, expected $1" >&2
		exit 1
	fi
}

check auto:0 missing
: > "$d/config"
check auto:0 empty
printf '#autorun=off\n \t# autorun_restart=yes\nautorun_extra=custom\nx=autorun=off\n' > "$d/config"
check auto:0 'comments and unrelated keys'
printf 'other=1\n\357\273\277 \tautorun\t= demo-1.py # program\r\n\tautorun_restart =\tyes \t\r\n' > "$d/config"
check demo-1.py:1 'BOM on a later line and CRLF'
printf 'autorun_restart=yes\nautorun_restart=no\nautorun=main.sh' > "$d/config"
check main.sh:1 'first restart flag and no final newline'
printf 'autorun=\nautorun=main.py\nautorun_restart=ye s\n' > "$d/config"
check off:0 'first empty value and internal blank'
printf 'autorun=../bad\nautorun=main.py\nautorun_restart=yes # comment\n' > "$d/config"
check auto:0 'hidden name and exact restart flag'
printf '\343\200\200autorun=demo.py\nautorun_restart=yes\343\200\200\n' > "$d/config"
check auto:0 'ideographic spaces are not ASCII blanks'
for val in off no 0; do
	printf 'autorun=%s\n' "$val" > "$d/config"
	check off:0 "$val"
done
for val in auto yes 1; do
	printf 'autorun=%s\n' "$val" > "$d/config"
	check auto:0 "$val"
done

# Stop after both values are fixed. Further definitions cannot override them.
printf 'autorun=off\nautorun_restart=yes\nautorun=other.py\nautorun_restart=no\n' > "$d/config"
reads=0
read() {
	reads=$((reads + 1))
	command read "$@"
}
check off:1 'first definitions'
test "$reads" -eq 2
echo 'PASS: autorun config parsing and early stop'
