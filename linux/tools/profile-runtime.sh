#!/bin/sh
# On the board or in a P4 Linux guest: sh /tmp/profile-runtime.sh
# For grouped reads, use sh /tmp/profile-runtime.sh batch [old-m5-config]
# For the drive import helpers, use sh /tmp/profile-runtime.sh sync
# For settings, use sh /tmp/profile-runtime.sh settings /tmp/fixture.txt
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
sample_memory() {
	repeats=$1
	shift
	pool_used
	for task in "$@"; do
		rm -f "$dir/ready" "$dir/done"
		sh "$0" sample "$dir" "$task" &
		worker=$!
		while [ ! -e "$dir/ready" ]; do kill -0 "$worker" || exit 1; done
		count=0
		while [ "$count" -lt "$repeats" ]; do
			"$task" || exit 1
			count=$((count + 1))
		done
		: > "$dir/done"
		wait "$worker"
		worker=
	done
}

# Alternate individual reads and a batch against an isolated fixture.
# Optional argument: pre-change m5-config for the individual reads.
if [ "${1:-}" = batch ]; then
	tool=/usr/bin/m5-config
	original=${2:-$tool}
	[ -x "$tool" ] && [ -x "$original" ] || exit 1
	export M5CFG_TMP=$dir M5CFG_BOOT_MNT=$dir M5CFG_ETC_BOARD=$dir
	printf '\357\273\277hostname=sample\r\nchannel=6\r\n# wifi_mode=sta\r\nwifi_psk=masked\r\nchannel=11\r\n' > "$dir/config.txt"
	printf 'network={\n ssid="test net"\n mode=2\n}\n' > "$dir/wpa_supplicant.conf"
	printf 'password=masked\n' > "$dir/credentials.txt"
	keys="hostname channel wifi_mode wifi_ssid wifi_psk password wifi_ap_prefix"
	separate() {
		for key in $keys; do "$original" get "$key" || return 1; done
	}
	together() { "$tool" get $keys; }
	printf 'sample\n6\nap\ntest net\nset\nset\n24\n' > "$dir/expected"
	separate > "$dir/old"
	together > "$dir/new"
	cmp "$dir/expected" "$dir/old"
	cmp "$dir/expected" "$dir/new"
	trial() {
		counters
		begin=$wall ticks=$cpu
		"$1" >/dev/null || exit 1
		counters
		echo "PERF $1 1 $begin $wall $((cpu-ticks))"
	}
	round=0
	while [ "$round" -lt 10 ]; do
		trial separate
		trial together
		trial together
		trial separate
		round=$((round+1))
	done
	separate_quiet() { separate >/dev/null; }
	together_quiet() { together >/dev/null; }
	sample_memory 3 separate_quiet together_quiet
	echo 'PASS batch'
	exit 0
fi

# Compare the installed save helpers with synthetic files on tmpfs. No
# device, live configuration, trigger, mount or flash writes are needed.
if [ "${1:-}" = sync ]; then
	worker_script=/usr/sbin/bootsyncd
	autorun_lib=/usr/lib/board/autorun.sh
	sed -n '/^cfg_norm()/,/^}/p; /^cfg_value()/,/^}/p; /^net_changed_keys()/,/^}/p; /^stage_files()/,/^}/p' "$worker_script" > "$dir/source"
	sed "s|/run/.bootsync-cfg-|$dir/.bootsync-cfg-|g" "$dir/source" > "$dir/lib"
	. "$dir/lib"
	if ! command -v stage_files >/dev/null; then
		# Older versions inlined the staging loop in import_snapshot.
		echo 'stage_files() {' > "$dir/old"
		sed -n '/^	VALID=1$/,/^	RESET=0$/p' "$worker_script" >> "$dir/old"
		echo 'test "$VALID" = 1' >> "$dir/old"
		echo '}' >> "$dir/old"
		. "$dir/old"
	fi
	log() { echo "$*" >&2; }
	MNT_POINT=$dir/input
	STAGE=$dir/stage
	mkdir "$MNT_POINT" "$STAGE"
	for name in wpa_supplicant.conf credentials.txt authorized_keys root_authorized_keys ble-bonds.dat; do
		echo fixture > "$MNT_POINT/$name"
	done
	cat > "$dir/before" <<'EOF'
hostname=board
wifi_mode=sta
wifi_ssid=home
wifi_pmf=1
wifi_ap_prefix=27
channel=6
country=JP
wifi_txpower=11
ntp_server=none
debug=0
sdio_mhz=5
watchdog=1
deepsleep=yes
lp_core=always
lp_program=sample.bin
lp_period=1s
brightness=80
auto_reboot=no
EOF
	sed 's/^channel=6/channel=11/; /^debug=/d' "$dir/before" > "$dir/after"
	printf 'text_color=amber\n' >> "$dir/after"
	cp "$dir/after" "$MNT_POINT/config.txt"
	printf 'autorun=sample.py\nautorun_restart=yes\n' > "$dir/run"
	cat "$dir/before" >> "$dir/run"
	diff_keys() {
		net_changed_keys "$dir/after" "$dir/before" &&
			[ "$CHANGED_KEYS" = " channel debug text_color" ]
	}
	reboot_option() { cfg_value "$dir/before" auto_reboot && [ "$CFG_VALUE" = no ]; }
	autorun_options() {
		. "$autorun_lib"
		autorun_config "$dir/run"
		[ "$AUTORUN_MODE" = sample.py ] && [ "$AUTORUN_RESTART" = 1 ]
	}
	for round in 1 2 3; do
		run diff_keys 5
		run stage_files 5
		run reboot_option 5
		run autorun_options 5
	done
	for name in wpa_supplicant.conf config.txt credentials.txt authorized_keys root_authorized_keys ble-bonds.dat; do
		cmp "$MNT_POINT/$name" "$STAGE/$name"
	done
	sample_memory 3 diff_keys stage_files reboot_option autorun_options
	echo 'PASS sync'
	exit 0
fi

# Pass a non-secret test copy of config.txt. The three menus run their
# actual data lookups with drawing and keyboard input stubbed out.
if [ "${1:-}" = settings ]; then
	[ "$#" -eq 2 ] && [ -f "$2" ] || {
		echo 'usage: sh profile-runtime.sh settings FILE' >&2
		exit 2
	}
	export M5CFG_TMP=$dir M5CFG_BOOT_MNT=$dir M5CFG_RUN_DIR=$dir
	export M5CFG_ETC_BOARD=$dir M5CFG_HOME_M5=$dir M5CFG_HOME_ROOT=$dir
	tool=/usr/bin/m5-config
	sed -n '1,/^is_ssh()/p; /^menu_wifi()/,/^}/p; /^menu_lpcore()/,/^}/p' "$tool" > "$dir/lib"
	sed -n '/^menu_ports()/,/^}/p' /usr/lib/board/m5-config-devices.sh >> "$dir/lib"
	sed -n '/^boot_hash()/,/^}/p; /^file_changed()/,/^}/p' /usr/sbin/bootsyncd >> "$dir/lib"
	sed -n '/^img_hash()/,/^}/p' /usr/lib/board/m5-config-write.sh >> "$dir/lib"
	. "$dir/lib"
	cp "$2" "$dir/config.txt"
	cp "$dir/config.txt" "$dir/config2"
	printf 'network={\n  ssid="fixture"\n  mode=2\n}\n' > "$dir/wpa_supplicant.conf"
	printf 'password=masked\nroot_password=masked\n' > "$dir/credentials.txt"
	dd if=/dev/zero of="$dir/fixture" bs=1024 count=256 2>/dev/null
	STATUS_TXT=$dir/status
	scr_clear() { :; }
	say() { :; }
	item() { :; }
	nosave_note() { :; }
	menu_pick() { REPLY=0; }
	early() { "$tool" get hostname >/dev/null; }
	absent() { "$tool" get wifi_pmf >/dev/null; }
	list() { "$tool" list >/dev/null; }
	lp() { menu_lpcore >/dev/null; }
	ports() { menu_ports >/dev/null; }
	wifi() { menu_wifi >/dev/null; }
	delta() { ! file_changed "$dir/config.txt" "$dir/config2"; }
	hash() { img_hash "$dir/fixture"; }

	for round in 1 2 3; do
		for task in early absent list lp ports wifi hash; do
			run "$task" 5
		done
		run delta 30
	done
	sample_memory 4 early absent list delta hash
	echo 'PASS settings'
	exit 0
fi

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

for round in 1 2 3; do
	run info 10
	run full_wifi 10
	run watch 50
	run flags 10
	run probe 30
done

sample_memory 8 info full_wifi flags probe
echo 'PASS runtime'
