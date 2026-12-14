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

sed -n '/^read_build_date()/,/^}/p' "$init/S05tmpfs" > "$d/date"
. "$d/date"
printf 'board=sample\nbuild_date=2026-01-02T04:05:06Z\nbuild_date=2027-01-03T00:00:00Z\n' > "$d/info"
read_build_date "$d/info"
test "$bd" = '2026-01-02 04:05:06'
printf 'build_date=2026-12-14T00:00:00Z' > "$d/info"
read_build_date "$d/info"
test "$bd" = '2026-12-14 00:00:00'
printf 'build_date=\n' > "$d/info"
read_build_date "$d/info"
test -z "$bd"
printf 'board=sample\n' > "$d/info"
read_build_date "$d/info"
test -z "$bd"
echo 'PASS: boot config readers'
