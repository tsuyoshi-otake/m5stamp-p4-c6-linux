#!/bin/sh
# On the board or in a P4 Linux guest: sh /tmp/profile-runtime.sh
# For diagnostics, use sh /tmp/profile-runtime.sh sysinfo /previous [zbb-path]
# For grouped reads, use sh /tmp/profile-runtime.sh batch [old-m5-config]
# For the drive import helpers, use sh /tmp/profile-runtime.sh sync
# For settings, use sh /tmp/profile-runtime.sh settings /tmp/fixture.txt
# Set PROFILE_M5_CONFIG=/usr/lib/board/m5-config-legacy for the shell
# baseline in batch or settings. An explicit path profiles whole sessions.
# To measure the C parser, compile profile-network-config.c for the guest,
# set PROFILE_NETWORK_CONFIG to the executable path and use the default mode.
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
	# The leading fields align the tick counters with columns 14..17.
	# shellcheck disable=SC2034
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

# Per-command warmup, three timed batches, then separate pool sampling.
if [ "${1:-}" = sysinfo ]; then
	old=${2:?path to the previous sysinfo}
	fast=${3:-}
	[ -x "$old" ] || exit 2
	before() { "$old" >/dev/null; }
	native() { /usr/sbin/sysinfo >/dev/null; }
	zbb() { "$fast" >/dev/null; }
	tasks="before native"
	if [ -n "$fast" ]; then
		[ -x "$fast" ] || exit 2
		tasks="$tasks zbb"
	fi
	for round in 1 2 3; do
		for task in $tasks; do run "$task" 10; done
	done
	# shellcheck disable=SC2086
	sample_memory 8 $tasks
	echo 'PASS sysinfo'
	exit 0
fi


# Alternate individual reads and a batch against an isolated fixture.
# Optional argument: pre-change m5-config for the individual reads.
if [ "${1:-}" = batch ]; then
	tool=${PROFILE_M5_CONFIG:-/usr/bin/m5-config}
	original=${2:-$tool}
	[ -x "$tool" ] && [ -x "$original" ] || exit 1
	export M5CFG_TMP="$dir" M5CFG_BOOT_MNT="$dir" M5CFG_ETC_BOARD="$dir"
	printf '\357\273\277hostname=sample\r\nchannel=6\r\n# wifi_mode=sta\r\nwifi_psk=masked\r\nchannel=11\r\n' > "$dir/config.txt"
	printf 'network={\n ssid="test net"\n mode=2\n}\n' > "$dir/wpa_supplicant.conf"
	printf 'password=masked\n' > "$dir/credentials.txt"
	keys="hostname channel wifi_mode wifi_ssid wifi_psk password wifi_ap_prefix"
	separate() {
		for key in $keys; do "$original" get "$key" || return 1; done
	}
	# shellcheck disable=SC2086  # Pass the fixed key list as separate arguments.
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
		# shellcheck source=/dev/null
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

# Pass a non-secret test copy of config.txt. Never source a binary CLI.
if [ "${1:-}" = settings ]; then
	if [ "$#" -ne 2 ] || [ ! -f "$2" ]; then
		echo 'usage: sh profile-runtime.sh settings FILE' >&2
		exit 2
	fi
	export M5CFG_TMP="$dir" M5CFG_BOOT_MNT="$dir" M5CFG_RUN_DIR="$dir"
	export M5CFG_ETC_BOARD="$dir" M5CFG_HOME_M5="$dir" M5CFG_HOME_ROOT="$dir"
	tool=${PROFILE_M5_CONFIG:-/usr/bin/m5-config}
	[ -x "$tool" ] || exit 1
	cp "$2" "$dir/config.txt"
	cp "$dir/config.txt" "$dir/config2"
	printf 'network={\n  ssid="fixture"\n  mode=2\n}\n' > "$dir/wpa_supplicant.conf"
	printf 'password=masked\nroot_password=masked\n' > "$dir/credentials.txt"
	dd if=/dev/zero of="$dir/fixture" bs=1024 count=256 2>/dev/null
	# delta and hash remain the legacy shell controls, not a native save.
	{
		sed -n '/^boot_hash()/,/^}/p; /^file_changed()/,/^}/p' /usr/sbin/bootsyncd
		sed -n '/^img_hash()/,/^}/p' /usr/lib/board/m5-config-write.sh
	} > "$dir/lib"
	# shellcheck source=/dev/null
	. "$dir/lib"
	if [ -z "${PROFILE_M5_CONFIG:-}" ] && [ "$(dd if="$tool" bs=2 count=1 2>/dev/null)" = '#!' ]; then
		# Preserve historical function-only measurements on old images.
		{
			sed -n '1,/^is_ssh()/p; /^menu_wifi()/,/^}/p; /^menu_lpcore()/,/^}/p' "$tool"
			sed -n '/^menu_ports()/,/^}/p' /usr/lib/board/m5-config-devices.sh
		} > "$dir/menus"
		# shellcheck source=/dev/null
		. "$dir/menus"
		# shellcheck disable=SC2034  # Used by menu_wifi in the extracted functions.
		STATUS_TXT=$dir/status
		scr_clear() { :; }
		say() { :; }
		item() { :; }
		nosave_note() { :; }
		menu_pick() { REPLY=0; }
		lp() { menu_lpcore >/dev/null; }
		ports() { menu_ports >/dev/null; }
		wifi() { menu_wifi >/dev/null; }
		menus="lp ports wifi"
		sampled=""
	else
		# Include startup, rendering to /dev/null, navigation, and exit.
		# Use read-only inputs and synthetic feature gates on both boards.
		# /bin/false satisfies the executable check without driving hardware.
		mkdir "$dir/lp_core"
		printf '8\n3\n0\n0\n0\n' > "$dir/lp"
		printf '6\n0\n0\n' > "$dir/ports"
		printf '1\n0\n0\n' > "$dir/wifi"
		visit() {
			M5CFG_FORCE_TOUCH="" M5CFG_M5_KEY="$dir/no-panel" M5CFG_STATUS_TXT="$dir/status" \
			M5CFG_SYS_BOARD="$dir" M5CFG_RAILS=/bin/false M5CFG_WRITER=/bin/false \
			M5CFG_BOOT_IMG="$dir/no-image" "$tool" menu < "$dir/$1"
		}
		check_screen() {
			visit "$1" > "$dir/out"
			grep -q "$2" "$dir/out" || { echo "missing screen: $2" >&2; exit 1; }
		}
		check_screen lp '== LP core =='
		check_screen ports '== Ports (expander) =='
		check_screen wifi '== Wi-Fi =='
		session_lp() { visit lp >/dev/null; }
		session_ports() { visit ports >/dev/null; }
		session_wifi() { visit wifi >/dev/null; }
		menus="session_lp session_ports session_wifi"
		sampled=$menus
	fi
	early() { "$tool" get hostname >/dev/null; }
	absent() { "$tool" get wifi_pmf >/dev/null; }
	list() { "$tool" list >/dev/null; }
	delta() { ! file_changed "$dir/config.txt" "$dir/config2"; }
	hash() { img_hash "$dir/fixture"; }

	for round in 1 2 3; do
		for task in early absent list $menus hash; do
			run "$task" 5
		done
		run delta 30
	done
	# shellcheck disable=SC2086  # Each sampled session is a separate task.
	sample_memory 4 early absent list delta hash $sampled
	echo 'PASS settings'
	exit 0
fi

init=/etc/init.d
# The C parser helper is test-only and does not generate a live WPA file.
# Give its measurement a separate label from the old full_wifi shell test.
if [ -n "${PROFILE_NETWORK_CONFIG:-}" ]; then
	[ -x "$PROFILE_NETWORK_CONFIG" ] || exit 2
else
	echo "Set PROFILE_NETWORK_CONFIG to include the native Wi-Fi parser measurement"
fi
: > "$dir/src"
sed -n '/^cached_comm=/p; /^running()/,/^}/p' /usr/sbin/watchdog-feed >> "$dir/src"
sed -n '/^password_auth_off()/,/^}/p' "$init/S85ssh" >> "$dir/src"
sed -n '/^enabled()/,/^}/p' "$init/S90watchdog" >> "$dir/src"
sed "s|/tmp/config.txt|$dir/config|g; s|/home/m5/.ssh/authorized_keys|$dir/keys|g" "$dir/src" > "$dir/functions"
. "$dir/functions"

CFG=$dir/config
printf '\357\273\277\t wifi_ssid \t=  "example = AP "  \r\nwifi_mode= a p \r\n wifi_psk = "12345678"\r\nwifi_pmf= 1 \r\nhostname=board\r\nwatchdog=1\r\nssh_password_auth=yes\r\nwifi_ssid=unused\n' > "$CFG"
native_wifi_read() { "$PROFILE_NETWORK_CONFIG" "$CFG"; }
wlan_present() { [ -e /sys/class/net/wlan0/ifindex ]; }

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
if wlan_present; then echo 'wlan0 present'; else echo 'wlan0 absent'; fi

for round in 1 2 3; do
	run info 10
	if [ -n "${PROFILE_NETWORK_CONFIG:-}" ]; then run native_wifi_read 10; fi
	run watch 50
	run flags 10
	run probe 30
done

if [ -n "${PROFILE_NETWORK_CONFIG:-}" ]; then
	sample_memory 8 info native_wifi_read flags probe
else
	sample_memory 8 info flags probe
fi
echo 'PASS runtime'
