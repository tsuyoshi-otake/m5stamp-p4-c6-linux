#!/bin/sh
# Run the actual country and power callbacks together. The fake radio keeps
# its last limit across reg set, so losing the record cannot pass unnoticed.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/tmp" "$d/run" "$d/boot" "$d/etc/board" "$d/sys/class/net/wlan0"
sed -n '
/^cfg_markers=/,/^NOSPACE=/p
/^select_cfg()/,/^}/p
/^country_record()/,/^}/p
/^country_readback()/,/^}/p
/^apply_country()/,/^}/p
/^txpower_board()/,/^}/p
/^txpower_want()/,/^}/p
/^txpower_apply()/,/^}/p
/^net_dispatch()/,/^}/p' linux/m3-lab/rootfs-overlay/etc/init.d/S40network |
	sed -E 's@/(boot|etc|tmp|run|sys|usr)/@$d/\1/@g' > "$d/lib"
. "$d/lib"
NET_DONE=$d/done COUNTRY_RESULT=$d/result
TXPW_BOARD=$d/etc/board/wifi-txpower TXPW_NET=$d/sys/class/net/wlan0
TXPW_RUN=$d/run/wifi-txpower TXPW_DONE=$TXPW_RUN.done
cfg=$d/boot/config.txt
echo 5 > "$TXPW_NET/ifindex"
echo up > "$TXPW_NET/operstate"
active=JP power=auto reject=no
net_note() { :; }
net_tick() { :; }
iw() {
	case "$*" in
		'reg get') echo "country $active: DFS-UNSET" ;;
		'reg reload') : ;;
		'reg set '*) active=$3 ;;
		'dev wlan0 set txpower limit '*)
			echo "$6" >> "$d/calls"
			[ "$reject" = no ] || return 1
			power=$(($6 / 100)) ;;
		'dev wlan0 set txpower auto')
			echo auto >> "$d/calls"
			[ "$reject" = no ] || return 1
			power=auto ;;
		'dev wlan0 info') echo "txpower $power.00 dBm" ;;
		*) return 1 ;;
	esac
}
limit() {
	printf 'country=JP\nwifi_txpower=13\n' > "$cfg"
	net_dispatch country wifi_txpower
	test "$power" = 13
	test "$(cat "$TXPW_DONE")" = '5 13'
	: > "$d/calls"
}
released() {
	test "$power" = auto
	test "$(cat "$d/calls")" = auto
	test ! -s "$TXPW_RUN"
	test ! -e "$TXPW_DONE"
	test ! -e "$TXPW_RUN.pre"
	test ! -e "$TXPW_RUN.auto"
}

# No earlier cap means no driver command. Test both key orders and the
# fast path where the requested country already matches the driver.
echo wifi_txpower=auto > "$cfg"
net_dispatch country
test ! -s "$d/calls"
for region in US JP; do
	for first in country wifi_txpower; do
		limit
		printf 'country=%s\nwifi_txpower=auto\n' "$region" > "$cfg"
		if [ "$first" = country ]; then net_dispatch country wifi_txpower
		else net_dispatch wifi_txpower country; fi
		test "$active" = "$region"
		grep -qx 'state=applied' "$COUNTRY_RESULT"
		net_dispatch wifi_txpower
		released
	done
done

# Removing both keys restores the Stamp's auto or the Tab5's 11 dBm.
limit
: > "$cfg"
net_dispatch country wifi_txpower
test "$active" = 00
released
echo 11 > "$TXPW_BOARD"
limit
: > "$cfg"
net_dispatch country wifi_txpower
test "$active" = 00
test "$power" = 11
test "$(cat "$d/calls")" = 1100
test "$(cat "$TXPW_DONE")" = '5 11'

# Reject the first release. A retry must select the same config file.
printf 'country=US\nwifi_txpower=auto\n' > "$cfg"
echo wifi_txpower=15 > "$d/tmp/config.txt"
: > "$d/calls"
reject=yes
net_dispatch country wifi_txpower
test "$power" = 11
test "$(cat "$d/calls")" = auto
test -f "$TXPW_RUN.auto"
: > "$d/calls"
reject=no
net_dispatch wifi_txpower
net_dispatch wifi_txpower
released

# A cap applied before association must also be undone, after link-up.
echo dormant > "$TXPW_NET/operstate"
echo wifi_txpower=13 > "$cfg"
txpower_apply pre "$cfg"
test "$power" = 13
: > "$d/calls"
printf 'country=JP\nwifi_txpower=auto\n' > "$cfg"
net_dispatch country wifi_txpower
test ! -s "$d/calls"
test -f "$TXPW_RUN.auto"
echo up > "$TXPW_NET/operstate"
net_dispatch wifi_txpower
released

# Same ifindex and same limit still require reapplication after a region
# change. Neither deferral nor a driver failure may leave a valid success.
for reason in dormant failed; do
	limit
	printf 'country=US\nwifi_txpower=13\n' > "$cfg"
	if [ "$reason" = dormant ]; then echo dormant > "$TXPW_NET/operstate"
	else reject=yes; fi
	net_dispatch country
	test "$(cat "$TXPW_DONE")" = '- 13'
	test "$(cat "$TXPW_RUN")" = 13
	reject=no
	echo up > "$TXPW_NET/operstate"
	: > "$d/calls"
	net_dispatch wifi_txpower
	test "$(cat "$d/calls")" = 1300
	test "$(cat "$TXPW_DONE")" = '5 13'
done
echo 'PASS country and Wi-Fi TX power transitions'
