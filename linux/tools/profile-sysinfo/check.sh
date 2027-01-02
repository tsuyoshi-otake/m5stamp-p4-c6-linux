#!/bin/sh
# Only run in the disposable init=/bin/sh guest.
set -e
phase=start
trap 'echo "SI exit $phase $?"' EXIT
[ ! -e /run/.bootsync-ready ] && [ ! -e /tmp/boot.img ]
[ ! -e /sys/class/net/wlan0 ]
phase=scan
/scan
echo 'SI scan pass'
phase=access
echo 1 >/proc/sys/kernel/dmesg_restrict
printf '%s' 'state=  demo\test' >/run/status.txt
chmod 644 /run/status.txt
# Same byte output except clocks, load and memory usage. Never print diagnostics.
normalize() {
	sed -e '/^== uptime /,/^== memory /{ /^==/!d; }' \
		-e 's/^MemFree:.*/MemFree: dynamic/' -e 's/^MemAvailable:.*/MemAvailable: dynamic/' \
		-e 's/^used .*/used dynamic/' -e 's/^largest_free .*/largest_free dynamic/' "$1" > "$1.norm"
}
# While SDIO is settling, arrivals would shift the 15-line kernel window.
# Only compare a pair if no new messages appeared during the three reads.
compare() {
	who=$1
	n=0
	for program in /previous /usr/sbin/sysinfo /zbb; do
		phase=$who$n
		file=/tmp/si.$n
		if [ "$who" = user ]; then
			/bench user "$n" > "$file" || return 1
		else
			"$program" > "$file" || return 1
		fi
		grep -q '^MemAvailable:' "$file" || return 1
		grep -q '^wlan0: not present$' "$file" || return 1
		grep -Fq 'state=  demo\test== usb lun ==' "$file" || return 1
		grep -q '^== last crash ==' "$file" || return 1
		normalize "$file" || return 1
		cmp "$file.norm" /tmp/si.0.norm >/dev/null || return 1
		n=$((n+1))
	done
}
sleep 2
for who in root user; do
	attempt=0
	while :; do
		dmesg > /tmp/messages.before
		status=0
		compare "$who" || status=$?
		dmesg > /tmp/messages.after
		if cmp /tmp/messages.before /tmp/messages.after >/dev/null; then
			[ "$status" = 0 ] || exit 1
			break
		fi
		attempt=$((attempt+1))
		[ "$attempt" -lt 4 ] || exit 1
		sleep 1
	done
	echo "SI $who pass"
done
phase=measure
/bench
phase=profile
cp /profile /tmp/profile-runtime.sh
sh /tmp/profile-runtime.sh sysinfo /previous /zbb
phase='done'
