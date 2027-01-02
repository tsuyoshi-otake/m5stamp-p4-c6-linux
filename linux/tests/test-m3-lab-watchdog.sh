#!/bin/sh
# Drive the actual feeder loop with a fake watchdog, /proc and clock.
set -eu
feed=$(dirname "$0")/../m3-lab/rootfs-overlay/usr/sbin/watchdog-feed
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
export PROC_ROOT="$d/proc" BOARD_WDT_DEV="$d/device" BOARD_WDT_TICK="$d/tick"
mkdir -p "$PROC_ROOT/10" "$PROC_ROOT/20" "$PROC_ROOT/30"
echo '10 (init) S 0 0' > "$PROC_ROOT/10/stat"
echo '20 (inetd) S 1 0' > "$PROC_ROOT/20/stat"
echo '30 (sh) S 1 0' > "$PROC_ROOT/30/stat"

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
		2) # A steady tick should read only the cached stat.
			test "$reads" -eq 1
			rm -r "$PROC_ROOT/20"
			echo '30 (inetd) S 1 0' > "$PROC_ROOT/30/stat" ;;
		3) test "$miss" -eq 0 ;;
		4) # The replacement PID must itself be cached and rechecked.
			test "$reads" -eq 1
			echo '30 (inetd) S 9 0' > "$PROC_ROOT/30/stat" ;;
		5) # Same PID and name, wrong parent. Rediscover inetd at a new PID.
			test "$miss" -eq 1
			echo '10 (inetd) S 1 0' > "$PROC_ROOT/10/stat" ;;
		6) test "$miss" -eq 0
			echo '10 (inetd) Z 1 0' > "$PROC_ROOT/10/stat" ;;
		7|8|9|10|11|12) test "$miss" -eq "$((step - 6))" ;;
		13) # Stay unfed until inetd returns.
			echo '30 (inetd) S 1 0' > "$PROC_ROOT/30/stat" ;;
		14) test "$miss" -eq 0
			echo '30 (sh) S 1 0' > "$PROC_ROOT/30/stat"
			: > "$PROC_ROOT/.es-inetd-stopped" ;;
		15|16|17|18|19|20|21) test "$miss" -eq 0 && test "$reads" -eq 0 || exit 1
			if [ "$step" = 21 ]; then : > "$PROC_ROOT/.es-inetd-request"; fi ;;
		22) # A stale stop marker must not mask failure after a new request.
			test "$miss" -eq 1
			kill -TERM "$$" ;;
		*) exit 1 ;;
	esac
	reads=0
}
EOF
sed '/^tick()/,/^}/d; s|/run/\.es-inetd-|"$PROC_ROOT"/.es-inetd-|g' "$feed" >> "$d/run"
sh -eu "$d/run" > "$d/log"
# Feed through five consecutive misses, pause for two ticks, resume, magic close.
test "$(cat "$d/device")" = '....................V'
test "$(grep -c 'no longer feeding' "$d/log")" -eq 1
echo 'PASS: watchdog tracks the live PID 1 listener, tolerates explicit stops and closes cleanly'
