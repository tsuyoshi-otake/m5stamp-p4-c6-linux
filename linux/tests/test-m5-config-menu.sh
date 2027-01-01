#!/bin/sh
# Exercise actual redraws without a screen, input device, or boot drive.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
usr=linux/m3-lab/rootfs-overlay/usr
tool=$usr/bin/m5-config
export M5CFG_TMP=$d M5CFG_BOOT_MNT=$d M5CFG_ETC_BOARD=$d M5CFG_RUN_DIR=$d
sed -n '1,/^is_ssh()/p; /^menu_wifi()/,/^}/p; /^menu_lpcore()/,/^}/p' "$tool" |
	sed 's/^eff_file()/find_file()/' > "$d/lib"
sed -n '/^menu_ports()/,/^}/p' "$usr/lib/board/m5-config-devices.sh" >> "$d/lib"
. "$d/lib"
eff_file() {
	echo "$1" >> "$d/reads"
	find_file "$1"
}
scr_clear() { :; }
say() { printf '%s\n' "$1"; }
item() { :; }
nosave_note() { :; }
menu_pick() { REPLY=0; }
STATUS_TXT=$d/status.txt

draw() {
	: > "$d/reads"
	"$1" > "$d/out"
	test "$(grep -cx config.txt "$d/reads")" -eq 1
	test "$(wc -l < "$d/reads")" -eq "$2"
}

# Each group must stop once the last requested first definition is found.
# A duplicate does not satisfy a different key. Ignore a BOM after line 1.
printf '\357\273\277\t lp_core = sleep\r\nlp_core=off\n\357\273\277lp_program=x\nlp_program= test * = x \r\nlp_period=\nlp_period=5s\nlast=ignored\n' > "$d/config.txt"
draw menu_lpcore 1
test "$_cfg_n" = 5
grep -Fxq ' core:sleep  period:' "$d/out"
grep -Fxq ' prog:test * = x' "$d/out"
printf '#lp_core=off\n\357\273\277lp_core=ignored\nlp_period=30s' > "$d/config.txt"
draw menu_lpcore 1
grep -Fxq ' core:(default always)  period:30s' "$d/out"
grep -Fxq ' prog:(lp.bin)' "$d/out"

printf 'ext5v_en=1\next_ant_en=0\next_ant_en=1\n' > "$d/config.txt"
draw menu_ports 1
test "$_cfg_n" = 2
grep -Fxq ' ext5v_en:1  ext_ant_en:0' "$d/out"
printf 'ext_ant_en=1' > "$d/config.txt"
draw menu_ports 1
grep -Fxq ' ext5v_en:0  ext_ant_en:1' "$d/out"

printf 'network={\n scan_ssid=1\n ssid="Guest Room"\r\n ssid="ignored"\n mode=2\n}\n' > "$d/wpa_supplicant.conf"
draw menu_wifi 2
grep -Fxq ' ap Guest Room no ip' "$d/out"
printf 'wifi_mode=sta\nwifi_ssid=\nwifi_ssid=ignored' > "$d/config.txt"
draw menu_wifi 2
grep -Fxq ' sta Guest Room no ip' "$d/out"
printf 'wifi_ssid=custom\n' > "$d/config.txt"
draw menu_wifi 2
grep -Fxq ' ap custom no ip' "$d/out"
printf 'wifi_ssid=literal * = $x\nwifi_mode=sta\nwifi_psk=hidden\n' > "$d/config.txt"
draw menu_wifi 1
test "$_cfg_n" = 2
grep -Fxq ' sta literal * = $x no ip' "$d/out"
test "$(sh "$tool" get wifi_ssid)" = 'literal * = $x'
test "$(sh "$tool" get wifi_psk)" = set
rm "$d/config.txt" "$d/wpa_supplicant.conf"
draw menu_wifi 2
grep -Fxq ' sta ? no ip' "$d/out"
echo 'PASS: one settings snapshot per menu redraw'
