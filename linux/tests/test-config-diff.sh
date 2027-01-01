#!/bin/sh
# Host-side check of bootsync's config.txt key diff (#39) under plain sh.
set -u

repo_root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
bootsync="$repo_root/linux/m3-lab/rootfs-overlay/usr/sbin/bootsyncd"
work=${TMPDIR:-/tmp}/cfgdiff-test.$$
trap 'rm -rf -- "$work"' EXIT HUP INT TERM
mkdir -p "$work"

sed -n '/^net_changed_keys()/,/^}/p' "$bootsync" > "$work/funcs.sh"
. "$work/funcs.sh"

fails=0
check() { # name, expected CHANGED_KEYS ("" = no change)
	seen=8:1
	check_rc=0
	net_changed_keys "$work/new.txt" "$work/old.txt" || check_rc=$?
	if [ "$seen" != 8:1 ]; then
		echo "FAIL: config diff overwrote the processed drive generation"
		fails=$((fails + 1))
	fi
	got=$CHANGED_KEYS
	# The caller only forwards keys on success. No change returns 1.
	want_rc=0
	[ -n "$2" ] || want_rc=1
	if [ "$got" = "$2" ] && [ "$check_rc" -eq "$want_rc" ]; then
		echo "ok: $1"
	else
		echo "FAIL: $1: expected '$2' rc=$want_rc got '$got' rc=$check_rc"
		fails=$((fails + 1))
	fi
}

cat > "$work/old.txt" <<'EOF'
hostname=stamp-p4
wifi_ssid=Net
wifi_psk=secret123
ssh_password_auth=no
autorun=main.py
EOF

cp "$work/old.txt" "$work/new.txt"
check "identical" ""

printf 'hostname=stamp-p4\nwifi_ssid=Net\nwifi_psk=secret123\nssh_password_auth=no\nautorun=main2.py\n' > "$work/new.txt"
check "autorun-only change" ""

printf 'hostname=stamp-p4\nwifi_ssid=Net\nwifi_psk=secret123\nssh_password_auth=yes\nautorun=main.py\n' > "$work/new.txt"
check "boot-only key" " ssh_password_auth"

printf '\357\273\277# comment\r\nhostname = stamp-p4\r\nwifi_ssid = Other\nwifi_psk=secret123\n\nssh_password_auth=no\nautorun=main.py\n' > "$work/new.txt"
check "BOM+CRLF+comment+spaces ssid change" " wifi_ssid"

# conf_get keeps trailing blanks in the value, so "stamp-p4 " counts as a
# change; the diff is faithful to that.
printf 'hostname=stamp-p4 \nwifi_ssid=Net\nwifi_psk=secret123\nssh_password_auth=no\nautorun=main.py\n' > "$work/new.txt"
check "trailing blank is a value change" " hostname"
printf 'hostname=stamp-p4\nwifi_ssid=Net\nwifi_psk=secret123\nssh_password_auth=no\nautorun=main.py\n' > "$work/new.txt"

printf 'hostname=stamp-p4\nwifi_ssid=Net\nwifi_psk=secret123\nssh_password_auth=no\nautorun=main.py\nwifi_mode=ap\n' > "$work/new.txt"
check "added wifi_mode" " wifi_mode"

echo wifi_ap_prefix=24 > "$work/old.txt"
echo wifi_ap_prefix=27 > "$work/new.txt"
check "SoftAP prefix" " wifi_ap_prefix"
: > "$work/new.txt"
check "remove SoftAP prefix" " wifi_ap_prefix"

printf 'hostname=first\nhostname=second\nwifi_ssid=Net\n' > "$work/old.txt"
printf 'hostname=first\nwifi_ssid=Net\n' > "$work/new.txt"
check "duplicate key, first wins" ""

printf 'hostname=first\nwifi_ssid=Net\n' > "$work/old.txt"
# The second occurrence is ignored by conf_get's first-wins read, so the
# effective value did not change.
printf 'hostname=first\nhostname=second\nwifi_ssid=Net\n' > "$work/new.txt"
check "duplicate added after first" ""

: > "$work/old.txt"
: > "$work/new.txt"
check "both files empty" ""
printf 'debug=\nwifi_mode=ap\ndebug=1' > "$work/new.txt"
check "empty baseline, new keys in file order, no final newline" " debug wifi_mode"

printf 'debug=\ndebug=1\nchannel=01\nperiod=1e2\n' > "$work/old.txt"
printf 'debug=\ndebug=2\nchannel=1\nperiod=100\n' > "$work/new.txt"
check "empty first value wins and numeric-looking values are text" " channel period"
printf 'debug=2\ndebug=\nchannel=01\nperiod=1e2\n' > "$work/new.txt"
check "empty first value replaced" " debug"

printf 'wifi_ssid=net=*?[ab]\\path\nwifi_psk=a=b=c\n' > "$work/old.txt"
printf '\357\273\277\twifi_ssid \t=\tnet=*?[ab]\\path\r\n  # ignored=x\r\nwifi_psk=a=b=c\r\nautorun_restart=no\r\n' > "$work/new.txt"
check "BOM, tabs, CRLF, comments, globs and embedded equals" ""
printf 'wifi_ssid=net=xa\\path\nwifi_psk=a=b=d\n' > "$work/new.txt"
check "globs are literal and changes after later equals count" " wifi_ssid wifi_psk"
printf 'wifi_ssid=net=*?[ab]\\path\nwifi_psk=a=b=c\t\r\n' > "$work/new.txt"
check "trailing tab before CRLF remains significant" " wifi_psk"

printf '# comment\n\357\273\277hostname=ignored\nhostname=old\n' > "$work/old.txt"
printf '# comment\n\357\273\277hostname=ignored\nhostname=new\n' > "$work/new.txt"
check "only the first line can start with a BOM marker" " hostname"

printf 'hostname=old\ncountry=JP\ndebug=0\nchannel=6\nwatchdog=\n' > "$work/old.txt"
printf 'wifi_mode=sta\nchannel=11\ndebug=0\nwifi_pmf=1\nhostname=new\nwifi_mode=ap\n' > "$work/new.txt"
check "old changes and removals precede additions in new order" " hostname country channel watchdog wifi_mode wifi_pmf"

printf ' =old\nvalid=same\n' > "$work/old.txt"
printf '\t=changed\nvalid=same\n' > "$work/new.txt"
check "a blank key cannot request a network apply" ""

# Include unchanged keys on both sides of two edits and a removal.
: > "$work/old.txt"
: > "$work/new.txt"
i=1
while [ "$i" -le 128 ]; do
	printf 'key%s=old%s\n' "$i" "$i" >> "$work/old.txt"
	case "$i" in
		2|127) printf 'key%s=new\n' "$i" >> "$work/new.txt" ;;
		64) ;;
		*) printf 'key%s=old%s\n' "$i" "$i" >> "$work/new.txt" ;;
	esac
	i=$((i + 1))
done
printf 'key129=added\n' >> "$work/new.txt"
check "128 keys with sparse edits" " key2 key64 key127 key129"

# Read or process errors must not suppress an apply, even as root.
rm -f "$work/new.txt"
check "missing new file -> full" full
mkdir "$work/new.txt"
check "directory instead of a readable new file -> full" full
rmdir "$work/new.txt"
printf 'debug=1\n' > "$work/new.txt"
mkdir "$work/no-tools"
PATH="$work/no-tools" check "unavailable comparison tool -> full" full 2>/dev/null

rm -f "$work/old.txt"
check "missing baseline -> full" full

# Check the caller too. A WPA edit plus a missing baseline must produce
# two separate apply arguments, including a standalone "full".
STAGE=$work/stage
live=$work/live
mkdir "$STAGE" "$live" || exit 1
sed -n '/^	NET_KEYS=""$/,/^	done$/p' "$bootsync" |
	sed 's|/tmp/\$name|$live/$name|g' > "$work/publish"
if grep -q '/tmp/' "$work/publish"; then exit 1; fi
file_changed() { return 0; }
echo test > "$STAGE/wpa_supplicant.conf"
echo debug=1 > "$STAGE/config.txt"
. "$work/publish"
[ "$NET_KEYS" = " wpa_supplicant.conf full" ] || exit 1
echo test2 > "$STAGE/wpa_supplicant.conf"
echo debug=0 > "$STAGE/config.txt"
. "$work/publish"
[ "$NET_KEYS" = " wpa_supplicant.conf debug" ] || exit 1

[ "$fails" -eq 0 ] && echo "PASS: config.txt changed-key detection" || exit 1
