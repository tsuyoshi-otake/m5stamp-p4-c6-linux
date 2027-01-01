#!/bin/sh
# Drive the actual feeder loop with a fake watchdog, /proc and clock.
set -eu
feed=$(dirname "$0")/../m3-lab/rootfs-overlay/usr/sbin/watchdog-feed
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
export PROC_ROOT="$d/proc" BOARD_WDT_DEV="$d/device" BOARD_WDT_TICK="$d/tick"
mkdir -p "$PROC_ROOT/10" "$PROC_ROOT/20" "$PROC_ROOT/30"
echo init > "$PROC_ROOT/10/comm"
echo inetd > "$PROC_ROOT/20/comm"
echo sh > "$PROC_ROOT/30/comm"

cat > "$d/run" <<'EOF'
reads=0
read() {
	reads=$((reads + 1))
	command read "$@"
}
step=0
tick() {
	step=$((step + 1))
	case "$step" in
		1) test "$reads" -eq 2 ;;
		2) # A steady tick should read only the cached comm.
			test "$reads" -eq 1
			rm -r "$PROC_ROOT/20"
			echo inetd > "$PROC_ROOT/30/comm" ;;
		3) test "$miss" -eq 0 ;;
		4) # The replacement PID must itself be cached and rechecked.
			test "$reads" -eq 1
			echo sleep > "$PROC_ROOT/30/comm" ;;
		5) # Same PID, different process. Rediscover inetd at a new PID.
			test "$miss" -eq 1
			echo inetd > "$PROC_ROOT/10/comm" ;;
		6) test "$miss" -eq 0
			echo init > "$PROC_ROOT/10/comm" ;;
		7|8|9|10|11|12) test "$miss" -eq "$((step - 6))" ;;
		13) # Stay unfed until inetd returns.
			echo inetd > "$PROC_ROOT/30/comm" ;;
		14) test "$miss" -eq 0
			kill -TERM "$$" ;;
		*) exit 1 ;;
	esac
	reads=0
}
EOF
sed '/^tick()/,/^}/d' "$feed" >> "$d/run"
sh -eu "$d/run" > "$d/log"
# Feed through five consecutive misses, pause for two ticks, resume, magic close.
test "$(cat "$d/device")" = '............V'
test "$(grep -c 'no longer feeding' "$d/log")" -eq 1
echo 'PASS: watchdog caches inetd, handles PID changes and closes cleanly'
