#!/bin/sh
# Exercise live network callbacks with commands and all file inputs isolated.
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
/^sync_time()/,/^}/p
/^ap_dhcp_status()/,/^}/p
/^net_dispatch()/,/^}/p' linux/m3-lab/rootfs-overlay/etc/init.d/S40network |
	sed -E 's@/(boot|etc|tmp|run|sys)/@$d/\1/@g; s@/dev/rtc0@$d/rtc0@g' > "$d/lib"
. "$d/lib"
NET_DONE=$d/done COUNTRY_RESULT=$d/result TXPW_DONE=$d/txdone TXPW_RUN=$d/tx
net_note() { echo "$*" >> "$d/events"; }
net_tick() { :; }
ssh_restart() { :; }
ntpd() { echo "$*" >> "$d/ntp"; }
proc_running() { case "$1" in ntpd) test "$busy" = yes ;; udhcpc) test "$lease" = existing ;; *) return 1 ;; esac; }
sta_authorized() { return 0; }
ifconfig() { echo "inet addr:$ip"; }
run_dhcp() { test "$lease" = new; }
dhcp_failed() { :; }
txpower_apply() { echo "$*" >> "$d/caps"; }
iw() {
	case "$*" in
		"reg get") echo "country $active: DFS-UNSET" ;;
		"reg set "*) test "$accept" = yes || return 1; test "$change" = yes || return 0; active=$3 ;;
		"reg reload") : ;;
		"dev wlan0 info") printf 'type AP\nssid %s\n' "$ap" ;;
		*) return 1 ;;
	esac
}
dhcp_server_ready() { test "$ready" = yes; }
net_status() { echo "$*" >> "$d/status"; }
check_ntp() {
	: > "$d/ntp"
	: > "$d/run/.sta-wait"
	CFG=/bogus
	if [ "$lease" = normal ]; then sync_time; else net_dispatch wifi_link; fi
	wait
	test "$(cat "$d/ntp")" = "$1"
}
ip=192.0.2.1 busy=no
echo ntp_server=other.test > "$d/etc/board/config.txt"
echo ntp_server=tmp.test > "$d/tmp/config.txt"
for lease in normal new existing; do
	printf '\357\273\277ntp_server=none\r\n' > "$d/boot/config.txt"
	check_ntp ''
	echo ntp_server=time.test > "$d/boot/config.txt"
	check_ntp '-n -q -p time.test'
	: > "$d/boot/config.txt"
	check_ntp '-n -q -p pool.ntp.org'
done
ip=0.0.0.0
check_ntp ''
lease=failed
check_ntp ''
lease=new busy=yes
check_ntp ''
busy=no
rm "$d/boot/config.txt"
mkdir "$d/boot/config.txt"
check_ntp ''
if apply_country live; then exit 1; fi
grep -qx 'requested=unreadable' "$COUNTRY_RESULT"
rmdir "$d/boot/config.txt"
check_ntp '-n -q -p tmp.test'
rm "$d/tmp/config.txt"
check_ntp '-n -q -p other.test'

active=00 accept=yes change=yes
echo up > "$d/sys/class/net/wlan0/operstate"
echo country=JPN > "$d/boot/config.txt"
if apply_country live; then exit 1; fi
grep -qx 'requested=invalid' "$COUNTRY_RESULT"
test "$active" = 00
echo country=jp > "$d/boot/config.txt"
echo country=US > "$d/tmp/wpa_supplicant.conf"
CONF=$d/generated
: > "$CONF"
net_dispatch wifi_txpower country
grep -qx 'applied=JP' "$COUNTRY_RESULT"
test "$(wc -l < "$d/caps")" -eq 1
: > "$d/boot/config.txt"
apply_country live
grep -qx 'applied=00' "$COUNTRY_RESULT"
CONF=$d/missing
apply_country
grep -qx 'applied=00' "$COUNTRY_RESULT"
mkdir "$d/not-a-file"
CONF=$d/not-a-file
if apply_country; then exit 1; fi
grep -qx 'requested=unreadable' "$COUNTRY_RESULT"
CONF=$d/tmp/wpa_supplicant.conf
change=no
if apply_country live; then exit 1; fi
grep -qx 'state=restart-required' "$COUNTRY_RESULT"
accept=no
if apply_country live; then exit 1; fi
grep -qx 'state=failed' "$COUNTRY_RESULT"
test "$(wc -l < "$d/caps")" -eq 2

printf 'status=AP_DHCP_FAILED\nwifi_mode=ap\nssid=test\n' > "$d/run/status.txt"
ap=test ready=no
net_dispatch ap_dhcp_status
ap=different ready=yes
net_dispatch ap_dhcp_status
test ! -f "$d/status"
ap=test
net_dispatch ap_dhcp_status
echo 'status=CONNECTED' > "$d/run/status.txt"
net_dispatch ap_dhcp_status
test "$(cat "$d/status")" = 'AP_ACTIVE 192.168.4.1 255.255.255.0 192.168.4.1 test ap'
echo "PASS: NTP selection, country confirmation and SoftAP DHCP recovery"
