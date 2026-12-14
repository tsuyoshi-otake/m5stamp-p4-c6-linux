#!/bin/sh
# Exercise boot parsers without touching a device, the host /tmp/config.txt
# or any credentials. Only the file arguments point into this fixture.
set -eu
init=linux/m3-lab/rootfs-overlay/etc/init.d
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
sed -n '/^config_value()/,/^}/p; /^[[:space:]]*lp_cr=/p' "$init/S05tmpfs" |
	sed 's|/tmp/config.txt|"$d/config"|g' > "$d/lp"
sed -n '/^cfg_markers=/,/^NOSPACE=/p' "$init/S40network" > "$d/wifi"
. "$d/lp"
. "$d/wifi"

# S05 uses defaults when the file or key is absent.
v=$(config_value lp_program)
test -z "$v"
printf ' #lp_core=off\r\n\tlp_program = x = y\r\nlp_period=2\tms\r\nlp_period=5s\nlp_core=always' > "$d/config"
test "$(config_value lp_core)" = always
test "$(config_value lp_program)" = 'x=y'
test "$(config_value lp_period)" = 2ms

printf '\357\273\277  wifi_ssid = "alpha beta"  \r\nwifi_ssid=ignored\nwifi_pmf= 1 \r\ncountry= j p\r\n' > "$d/config"
test "$(conf_get wifi_ssid "$d/config" "$UNQUOTE")" = 'alpha beta'
test "$(conf_get wifi_pmf "$d/config" "$NOSPACE")" = 1
test "$(conf_get country "$d/config" "${NOSPACE}y/abcdefghijklmnopqrstuvwxyz/ABCDEFGHIJKLMNOPQRSTUVWXYZ/;")" = JP
echo 'PASS: boot config readers'
