#!/bin/sh
# Compare S40's single-pass reader to the original per-key sed filters.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
s=linux/m3-lab/rootfs-overlay/etc/init.d/S40network
sed -n '/^cfg_markers=/,/^NOSPACE=/p; /^read_wifi_settings()/,/^}/p; /^config_wifi()/,/^}/p; /^wlan_present()/,/^}/p' "$s" |
	sed 's|/run/wpa_cfg.conf|"$d/wpa"|g; s|/sys/class/net|"$d/net"|g' > "$d/lib"
. "$d/lib"
CFG=$d/config
mkdir "$d/bin"
export d
real_sed=$(command -v sed)
export real_sed
cat > "$d/bin/sed" <<'EOF'
#!/bin/sh
echo call >> "$d/calls"
exec "$real_sed" "$@"
EOF
chmod +x "$d/bin/sed"
check() {
	: > "$d/calls"
	original_path=$PATH
	PATH="$d/bin:$PATH"
	read_wifi_settings
	PATH=$original_path
	test "$(cat "$d/calls")" = call
	rm "$d/calls"
	test "$w_ssid" = "$(conf_get wifi_ssid "$CFG" "$UNQUOTE")"
	test "$w_psk" = "$(conf_get wifi_psk "$CFG" "$UNQUOTE")"
	test "$w_mode" = "$(conf_get wifi_mode "$CFG" "$NOSPACE")"
	test "$w_pmf_cfg" = "$(conf_get wifi_pmf "$CFG" "$NOSPACE")"
	test "$cfg_host" = "$(conf_get hostname "$CFG" "$NOSPACE")"
}
printf '\357\273\277\twifi_ssid = " room = one "\t\r\nwifi_mode=a p\r\n wifi_psk\t=\t"12345678" \r\n wifi_pmf= 1 \r\nhostname= board- 1' > "$CFG"
check
CONF=default
config_wifi >/dev/null
test "$CONF" = "$d/wpa"
grep -Fq 'ssid=" room = one "' "$CONF"
grep -q 'mode=2' "$CONF"
grep -q 'ieee80211w=1' "$CONF"
grep -q 'psk="12345678"' "$CONF"

printf 'wifi_ssid=\nwifi_ssid=ignored\nwifi_psk=\nwifi_psk=ignored\nwifi_mode=\nwifi_mode=ap\n#hostname=b\n\357\273\277hostname=c\n' > "$CFG"
check
CONF=default
config_wifi >/dev/null
test "$CONF" = default
printf ' wifi_ssid=one  \nwifi_psk=abc=defgh\r\nwifi_mode=s\tta\nwifi_pmf=1\t\nhostname=a b\t c\n' > "$CFG"
check
printf '%s\n' 'xwifi_ssid=ignore' 'wifi_ssid=$(false)*[a]' 'wifi_psk=a"bcdefg' 'wifi_pmf=0' > "$CFG"
check
config_wifi >/dev/null
test "$CONF" = default
rm "$CFG"
read_wifi_settings
test -z "$w_ssid$w_psk$w_mode$w_pmf_cfg$cfg_host"

# sysfs is authoritative even when the interface has no address yet.
ifconfig() { echo "$*" >> "$d/calls"; }
mkdir -p "$d/net/wlan0"
if wlan_present; then exit 1; fi
echo 2 > "$d/net/wlan0/ifindex"
wlan_present
test ! -e "$d/calls"
mv "$d/net" "$d/hidden"
wlan_present
test "$(cat "$d/calls")" = wlan0
echo 'PASS: S40 Wi-Fi snapshot and interface probe'
