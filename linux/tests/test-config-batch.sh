#!/bin/sh
# Compare the complete output (including final newlines) with single reads.
set -eu
tool=$(dirname "$0")/../m3-lab/rootfs-overlay/usr/bin/m5-config
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
export M5CFG_TMP="$d/published files" M5CFG_ETC_BOARD="$d/board" M5CFG_BOOT_MNT="$d/boot"
export M5CFG_HOME_M5="$d/m5" M5CFG_HOME_ROOT="$d/root" M5CFG_RUN_DIR="$d/run"
mkdir -p "$M5CFG_TMP" "$M5CFG_ETC_BOARD" "$M5CFG_BOOT_MNT" "$M5CFG_RUN_DIR" \
	"$M5CFG_HOME_M5/.ssh" "$M5CFG_HOME_ROOT/.ssh"

get() { sh "$tool" get "$@"; }
batch() {
	printf '%b\n' "$1" > "$d/expected"
	shift
	: > "$d/singles"
	for key in "$@"; do
		get "$key" >> "$d/singles"
	done
	cmp "$d/expected" "$d/singles"
	get "$@" > "$d/batch"
	cmp "$d/singles" "$d/batch"
}
reject() {
	rc=0
	get "$@" > "$d/out" 2> "$d/err" || rc=$?
	if [ "$rc" -ne 64 ] || [ -s "$d/out" ]; then
		echo "FAIL: get $* must return 64 without partial output (got $rc)" >&2
		exit 1
	fi
}

batch '(unset)\nsta\n(unset)\n24\nauto (board default)\nnot set\nnot set\nnot set' \
	hostname wifi_mode wifi_ssid wifi_ap_prefix wifi_txpower password root_password wifi_psk

# The published file wins over the mounted copy and built-in defaults.
printf 'hostname=board\n' > "$M5CFG_ETC_BOARD/config.txt"
printf 'hostname=drive\n' > "$M5CFG_BOOT_MNT/config.txt"
printf '11\n' > "$M5CFG_ETC_BOARD/wifi-txpower"
printf 'network={\n\tssid="Board SSID"\n}\n' > "$M5CFG_ETC_BOARD/wpa_supplicant.conf"
batch 'drive\nBoard SSID\nsta\n11 (board default)' hostname wifi_ssid wifi_mode wifi_txpower
printf 'network={\n\tscan_ssid=1\n\tssid="Room 1=Example"\r\n\tmode=2\n}\n' > "$M5CFG_BOOT_MNT/wpa_supplicant.conf"
{
	printf '\357\273\277\thostname = first \r\nhostname=second\r\n#country=ignored\r\n'
	printf 'wifi_ssid=\r\nwifi_ssid=ignored\r\nwifi_mode=\r\n'
	printf 'wifi_psk=fixture\r\nroot_password=wrong-file\r\n'
	printf 'watchdog= \t\r\nwatchdog=1\r\ncountry=JP'
} > "$M5CFG_TMP/config.txt"
printf '\357\273\277password=fixture\r\npassword=\r\nroot_password=\r\nroot_password=ignored' > "$M5CFG_TMP/credentials.txt"
batch 'set\nfirst\nnot set\nJP\nset\nfirst\n(unset)\nset' \
	password hostname root_password country wifi_psk hostname watchdog password
batch 'ap\nRoom 1=Example\nap\n24\n11 (board default)' \
	wifi_mode wifi_ssid wifi_mode wifi_ap_prefix wifi_txpower
batch 'Room 1=Example\nRoom 1=Example' wifi_ssid wifi_ssid

printf 'wifi_mode=sta\nwifi_ssid=Published Example\nwifi_psk=\nwifi_psk=ignored\nwifi_ap_prefix=27\nwifi_txpower=8\n' > "$M5CFG_TMP/config.txt"
printf 'root_password=fixture\n' > "$M5CFG_TMP/credentials.txt"
batch 'Published Example\nsta\n27\n8\nnot set\nset\nnot set' \
	wifi_ssid wifi_mode wifi_ap_prefix wifi_txpower wifi_psk root_password password

# These two file-valued reads remain available alone. Use inert text only.
for key in authorized_keys root_authorized_keys; do
	case "$key" in
		authorized_keys) home=$M5CFG_HOME_M5 ;;
		root_authorized_keys) home=$M5CFG_HOME_ROOT ;;
	esac
	test "$(get "$key")" = 'no keys'
	printf '# %s fixture\n# second line\n' "$key" > "$home/.ssh/authorized_keys"
	get "$key" > "$d/out"
	cmp "$home/.ssh/authorized_keys" "$d/out"
	reject "$key" hostname
	reject country "$key"
	reject "$key" "$key"
done
reject authorized_keys root_authorized_keys
reject unknown hostname
reject hostname unknown wifi_ssid
reject password wifi_txpower unknown
reject country ''
reject 'hostname country' debug
echo 'PASS: batch get matches single reads and rejects invalid batches before output'
