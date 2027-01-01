#!/bin/sh
# On the board or in a P4 Linux guest: sh /tmp/profile-runtime.sh
# Use the installed functions with synthetic settings and process names.
# Never invoke a service or touch the live configuration or watchdog.
set -e

pool_used() {
	while read -r field bytes; do
		if [ "$field" = used ]; then return 0; fi
	done < /sys/kernel/board/nommu_pool
	return 1
}
# Keep sampling out of the timing runs. A sample may miss a short peak.
if [ "${1:-}" = sample ]; then
	pool_used
	base=$bytes high=$bytes samples=0
	: > "$2/ready"
	while [ ! -e "$2/done" ]; do
		pool_used
		samples=$((samples + 1))
		[ "$bytes" -le "$high" ] || high=$bytes
	done
	echo "POOL $3 $base $high $((high-base)) $samples"
	exit 0
fi

dir=$(mktemp -d /tmp/runtime.XXXXXX)
case "$dir" in /tmp/runtime.??????) [ -d "$dir" ] || exit 1 ;; *) exit 1 ;; esac
worker=
cleanup() {
	if [ -n "$worker" ]; then
		kill "$worker" 2>/dev/null || :
		wait "$worker" 2>/dev/null || :
	fi
	rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

init=/etc/init.d
sed -n '/^cfg_markers=/,/^NOSPACE=/p; /^read_wifi_settings()/,/^}/p; /^config_wifi()/,/^}/p; /^wlan_present()/,/^}/p' "$init/S40network" > "$dir/src"
sed -n '/^cached_comm=/p; /^running()/,/^}/p' /usr/sbin/watchdog-feed >> "$dir/src"
sed -n '/^password_auth_off()/,/^}/p' "$init/S85ssh" >> "$dir/src"
sed -n '/^enabled()/,/^}/p' "$init/S90watchdog" >> "$dir/src"
sed "s|/run/wpa_cfg.conf|$dir/wpa|g; s|/tmp/config.txt|$dir/config|g; s|/home/m5/.ssh/authorized_keys|$dir/keys|g" "$dir/src" > "$dir/functions"
. "$dir/functions"

CFG=$dir/config
printf '\357\273\277\t wifi_ssid \t=  "example = AP "  \r\nwifi_mode= a p \r\n wifi_psk = "12345678"\r\nwifi_pmf= 1 \r\nhostname=board\r\nwatchdog=1\r\nssh_password_auth=yes\r\nwifi_ssid=unused\n' > "$CFG"
if command -v read_wifi_settings >/dev/null; then
	full_wifi() { config_wifi >/dev/null; cfg_mode=$w_mode; }
else
	# Original start() read two more fields after config_wifi.
	full_wifi() {
		config_wifi >/dev/null
		cfg_mode=$(conf_get wifi_mode "$CFG" "$NOSPACE")
		cfg_host=$(conf_get hostname "$CFG" "$NOSPACE")
	}
	wlan_present() { ifconfig wlan0 >/dev/null 2>&1; }
fi

PROC_ROOT=$dir/procs
n=100
while [ "$n" -lt 132 ]; do
	mkdir -p "$PROC_ROOT/$n"
	echo sh > "$PROC_ROOT/$n/comm"
	n=$((n + 1))
done
echo inetd > "$PROC_ROOT/131/comm"
watch() { running inetd; }
info() { /usr/sbin/sysinfo >/dev/null; }
flags() { enabled && ! password_auth_off; }
probe() { wlan_present || :; }
full_wifi
[ "$w_ssid" = "example = AP " ] && [ "$cfg_mode" = ap ] && [ "$w_pmf" = 1 ] &&
	[ "$cfg_host" = board ] && [ "$w_psk" = 12345678 ] && [ "$CONF" = "$dir/wpa" ] || exit 1
grep -q 'ieee80211w=1' "$dir/wpa"
if wlan_present; then echo 'wlan0 present'; else echo 'wlan0 absent'; fi

# The benchmark shell has a single-word comm. Fields 14..17 include
# reaped children. Use integer ticks and guest uptime, not host time.
counters() {
	read -r wall rest < /proc/uptime
	read -r pid comm state ppid pgrp session tty tpgid flt minf cminf majf cmajf usr sys cusr csys rest < /proc/$$/stat
	cpu=$((usr + sys + cusr + csys))
}
run() {
	"$1" || exit 1
	counters
	begin=$wall ticks=$cpu count=0
	while [ "$count" -lt "$2" ]; do
		"$1" || exit 1
		count=$((count + 1))
	done
	counters
	echo "PERF $1 $count $begin $wall $((cpu-ticks))"
}
for round in 1 2 3; do
	run info 10
	run full_wifi 10
	run watch 50
	run flags 10
	run probe 30
done

pool_used
for task in info full_wifi flags probe; do
	rm -f "$dir/ready" "$dir/done"
	sh "$0" sample "$dir" "$task" &
	worker=$!
	while [ ! -e "$dir/ready" ]; do kill -0 "$worker" || exit 1; done
	count=0
	while [ "$count" -lt 8 ]; do
		"$task" || exit 1
		count=$((count + 1))
	done
	: > "$dir/done"
	wait "$worker"
	worker=
done
echo 'PASS runtime'
