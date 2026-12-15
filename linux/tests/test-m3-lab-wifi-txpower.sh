#!/bin/sh
# S40network wifi_txpower (#55): the C6's Wi-Fi transmit power cap.  The
# value comes from config.txt (8-20 dBm or auto), else from the board's
# /etc/board/wifi-txpower (11 on the Tab5), else auto.  It is set on a
# link that is up -- after the association or the SoftAP start, never in
# the middle of the 4-way handshake -- and the link it was set on is
# recorded for bootsyncd, which asks again after a reconnection.
set -u

repo_root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
script="$repo_root/linux/m3-lab/rootfs-overlay/etc/init.d/S40network"
tab5_default="$repo_root/linux/m3-lab/rootfs-overlay-tab5/etc/board/wifi-txpower"
tmp=${TMPDIR:-/tmp}/wifi-txpower-test.$$
trap 'rm -rf -- "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp"

sed -n '/^cfg_markers=/,/^}/p; /^txpower_board()/,/^}/p; /^txpower_want()/,/^}/p; /^txpower_apply()/,/^}/p' \
	"$script" | sed 's|/usr/lib/board/link-txpower|"$tmp/helper"|g' > "$tmp/funcs.sh"
NOSPACE='s/ //g;'

TXPW_RUN="$tmp/run"
TXPW_DONE="$tmp/done"
TXPW_BOARD="$tmp/board"
TXPW_NET="$tmp/net"
CFG="$tmp/config.txt"

# Stubs: iw records its arguments and answers "info" with the power the C6
# would report; IW_FAIL=1 makes "set" fail.
iw() {
	echo "iw $*" >> "$tmp/log"
	case "$*" in
		"dev wlan0 info")
			printf 'Interface wlan0\n\ttype managed\n\ttxpower %s.00 dBm\n' "$IW_POWER" ;;
		*set*)
			[ "$IW_FAIL" = 1 ] && return 1
			return 0 ;;
	esac
}
net_note() { echo "note $1" >> "$tmp/log"; }

. "$tmp/funcs.sh"

fails=0
pass() { echo "ok: $1"; }
fail() { echo "FAIL: $1"; fails=$((fails + 1)); }
# setup CONFIG BOARD OPERSTATE IFINDEX: a fresh state
setup() {
	rm -rf "$tmp/log" "$TXPW_RUN" "$TXPW_RUN.pre" "$TXPW_RUN.auto" "$TXPW_DONE" "$TXPW_BOARD" "$TXPW_NET" "$CFG"
	[ -n "$1" ] && printf '%s\n' "$1" > "$CFG"
	[ -n "$2" ] && echo "$2" > "$TXPW_BOARD"
	mkdir -p "$TXPW_NET"
	echo "$3" > "$TXPW_NET/operstate"
	echo "$4" > "$TXPW_NET/ifindex"
	IW_POWER=11
	IW_FAIL=0
}
log_has() { grep -qF -- "$1" "$tmp/log" 2>/dev/null; }
file_is() { [ "$(cat "$1" 2>/dev/null)" = "$2" ]; }

# 1. The Tab5 image ships 11 as the board default.
[ "$(cat "$tab5_default" 2>/dev/null)" = 11 ] &&
	pass "the Tab5 board default is 11 dBm" ||
	fail "rootfs-overlay-tab5/etc/board/wifi-txpower is '$(cat "$tab5_default" 2>/dev/null)'"

# 2. No key: the board default, set on a connected link; the link is recorded.
setup "hostname=t" 11 up 21
txpower_apply live "$CFG"
log_has "iw dev wlan0 set txpower limit 1100" &&
	pass "board default 11 -> limit 1100 mBm" || fail "board default: $(cat "$tmp/log")"
file_is "$TXPW_DONE" "21 11" && pass "the interface is recorded (ifindex value)" ||
	fail "done file: '$(cat "$TXPW_DONE" 2>/dev/null)'"
file_is "$TXPW_RUN" 11 && pass "the cap is published for bootsyncd" ||
	fail "run file: '$(cat "$TXPW_RUN" 2>/dev/null)'"
log_has "note M3-lab: Wi-Fi TX power limit 11 dBm (the C6 reports 11 dBm)" &&
	pass "the console line has the C6's answer" || fail "note: $(cat "$tmp/log")"

# 3. The key wins over the board default; blanks around "=" and CRLF are fine.
setup "$(printf 'wifi_txpower = 15\r')" 11 up 21
IW_POWER=15
txpower_apply live "$CFG"
log_has "iw dev wlan0 set txpower limit 1500" && pass "wifi_txpower=15 -> 1500 mBm" ||
	fail "key: $(cat "$tmp/log")"

# 4. The limits of the range.
for v in 8 20; do
	setup "wifi_txpower=$v" 11 up 21
	txpower_apply live "$CFG"
	log_has "iw dev wlan0 set txpower limit ${v}00" && pass "wifi_txpower=$v accepted" ||
		fail "wifi_txpower=$v: $(cat "$tmp/log")"
done

# 5. Invalid values are reported and the board default applies.
for v in 7 21 abc 11.5; do
	setup "wifi_txpower=$v" 11 up 21
	txpower_apply live "$CFG"
	log_has "CONFIG ERROR: wifi_txpower=$v is not 8-20 or auto; using 11" &&
		log_has "iw dev wlan0 set txpower limit 1100" &&
		pass "wifi_txpower=$v rejected, board default used" ||
		fail "wifi_txpower=$v: $(cat "$tmp/log")"
done

# 6. auto: nothing to do on a fresh boot; the run file is empty.
setup "wifi_txpower=auto" 11 up 21
txpower_apply live "$CFG"
[ ! -s "$tmp/log" ] && [ -f "$TXPW_RUN" ] && [ ! -s "$TXPW_RUN" ] &&
	pass "auto: no iw call, empty run file" || fail "auto: $(cat "$tmp/log" 2>/dev/null)"

# 7. auto after a cap was set this boot: back to the C6 default, once.
setup "wifi_txpower=auto" 11 up 21
echo "21 11" > "$TXPW_DONE"
txpower_apply live "$CFG"
log_has "iw dev wlan0 set txpower auto" && [ ! -e "$TXPW_DONE" ] &&
	pass "auto undoes an earlier cap" || fail "auto undo: $(cat "$tmp/log")"
# The same after bootsyncd marked the record stale on a dropped link.
setup "wifi_txpower=auto" 11 dormant 21
echo "- 11" > "$TXPW_DONE"
txpower_apply live "$CFG"
log_has "iw dev wlan0 set txpower auto" && [ ! -e "$TXPW_DONE" ] &&
	pass "auto undoes a cap whose record is stale" || fail "auto undo stale: $(cat "$tmp/log")"

# 8. No key and no board file (the Stamp-P4): auto, nothing sent.
setup "hostname=t" "" up 21
txpower_apply live "$CFG"
[ ! -s "$tmp/log" ] && pass "no board default: nothing sent" ||
	fail "no default: $(cat "$tmp/log")"

# 9. A live request before the station is authorized (operstate dormant,
# as wpa_supplicant leaves it; the driver never drops carrier) waits for
# bootsyncd; start() passes "up" (also for a SoftAP) and sets it anyway.
setup "hostname=t" 11 dormant 21
txpower_apply live "$CFG"
! log_has "set txpower" && file_is "$TXPW_RUN" 11 &&
	pass "not authorized: nothing sent, the cap published" || fail "dormant: $(cat "$tmp/log")"
txpower_apply up "$CFG"
log_has "iw dev wlan0 set txpower limit 1100" && file_is "$TXPW_DONE" "21 11" &&
	pass "up: set and recorded while dormant" || fail "up: $(cat "$tmp/log")"

# 10. iw fails: said on the console, no link recorded (bootsyncd asks again).
setup "hostname=t" 11 up 21
IW_FAIL=1
txpower_apply live "$CFG"
log_has "could not set the Wi-Fi TX power limit (11 dBm)" && [ ! -e "$TXPW_DONE" ] &&
	pass "a failed set is reported and not recorded" || fail "iw fail: $(cat "$tmp/log")"

# 10b. "pre", before wpa_supplicant starts: the cap is sent whatever the
# link state, quietly and unrecorded; auto sends nothing (not even an undo);
# a bad value falls back without a console note; a failure is said on
# start()'s own output.
setup "hostname=t" 11 dormant 21
txpower_apply pre "$CFG"
log_has "iw dev wlan0 set txpower limit 1100" && ! log_has "note" && [ ! -e "$TXPW_DONE" ] &&
	pass "pre: sent before the link, quiet, not recorded" || fail "pre: $(cat "$tmp/log")"
setup "wifi_txpower=auto" 11 dormant 21
echo "21 11" > "$TXPW_DONE"
txpower_apply pre "$CFG"
[ ! -s "$tmp/log" ] && file_is "$TXPW_DONE" "21 11" &&
	pass "pre: auto sends nothing" || fail "pre auto: $(cat "$tmp/log")"
setup "wifi_txpower=abc" 11 dormant 21
txpower_apply pre "$CFG"
log_has "iw dev wlan0 set txpower limit 1100" && ! log_has "CONFIG ERROR" &&
	pass "pre: a bad value uses the board default without a note" || fail "pre bad: $(cat "$tmp/log")"
setup "hostname=t" 11 dormant 21
IW_FAIL=1
o=$(txpower_apply pre "$CFG")
[ "$o" = "M3-lab: could not set the Wi-Fi TX power limit before the scan (11 dBm)" ] &&
	pass "pre: a failure is said on start()'s output" || fail "pre fail: '$o'"

# A startup limit can be set before any verified link record exists.
setup "wifi_txpower=13" 11 dormant 21
txpower_apply pre "$CFG"
echo wifi_txpower=auto > "$CFG"
txpower_apply live "$CFG"
! log_has "set txpower auto" && [ -f "$TXPW_RUN.auto" ] &&
	pass "defer pre-scan undo during handshake" || fail "pre undo too early or lost"
echo up > "$TXPW_NET/operstate"
IW_FAIL=1
txpower_apply live "$CFG"
[ -f "$TXPW_RUN.auto" ] && [ -f "$TXPW_RUN.pre" ] &&
	pass "keep failed auto request" || fail "dropped failed auto request"
IW_FAIL=0
txpower_apply live "$CFG"
txpower_apply live "$CFG"
[ "$(grep -c 'set txpower auto' "$tmp/log")" = 2 ] &&
	[ ! -e "$TXPW_RUN.auto" ] && [ ! -e "$TXPW_RUN.pre" ] &&
	pass "undo once after retry" || fail "auto retry or cleanup"

# Same parser as conf_get, including first match and a missing final LF.
setup "hostname=x" 11 up 21
printf '\357\273\277\t wifi_txpower \t= \t1 5 \r\nwifi_txpower=8' > "$CFG"
txpower_want "$CFG"
[ "$TXPW" = 15 ] && pass "BOM, CRLF and the first key" || fail "first value: $TXPW"
printf ' #wifi_txpower=8\nwifi_txpower_extra=20\nwifi_txpower=13' > "$CFG"
txpower_want "$CFG"
[ "$TXPW" = 13 ] && pass "ignore comments and partial keys, no final LF" || fail "last value: $TXPW"

# The native helper is called only after link authorization. The driver
# reports a cached value. Do not accept a reply for a replaced link.
cat > "$tmp/helper" <<'EOF'
#!/bin/sh
echo "helper $*" >> "$TROOT/log"
case "$RESULT" in
  fail) exit 1 ;;
  replace) echo 37 > "$TROOT/net/ifindex" ;;
  down) echo dormant > "$TROOT/net/operstate" ;;
esac
exit 0
EOF
chmod +x "$tmp/helper"
TROOT=$tmp
export TROOT RESULT
RESULT=ok
setup "wifi_txpower=13" 11 dormant 21
txpower_apply live "$CFG"
[ ! -s "$tmp/log" ] && file_is "$TXPW_RUN" 13 && pass "no helper during handshake" ||
	fail "ran link helper before authorization"
echo up > "$TXPW_NET/operstate"
txpower_apply live "$CFG"
log_has "helper 21 13" && ! log_has "iw " && file_is "$TXPW_DONE" "21 13" &&
	pass "one verified helper instead of the iw pipeline" || fail "verified limit"
for RESULT in fail replace down; do
	setup "wifi_txpower=13" 11 up 21
	echo '21 13' > "$TXPW_DONE"
	txpower_apply live "$CFG"
	file_is "$TXPW_DONE" "- 13" && ! log_has "iw " &&
		pass "retry on $RESULT" || fail "accepted $RESULT"
done
RESULT=ok
setup "wifi_txpower=auto" 11 up 21
echo "21 11" > "$TXPW_DONE"
txpower_apply live "$CFG"
log_has "iw dev wlan0 set txpower auto" && ! log_has "helper " && [ ! -f "$TXPW_DONE" ] &&
	pass "auto still removes the cap" || fail "auto after helper"

# 11. start() sets the cap before wpa_supplicant starts (station and
# SoftAP), right after the station's association and right after a SoftAP
# that came up, and the config key has a live apply.
[ "$(sed -n '/^start() {/,/^}/p' "$script" | grep -B1 -c '^	*start_wpa$')" -ge 2 ] &&
	[ "$(sed -n '/^start() {/,/^}/p' "$script" | grep -B1 '^	*start_wpa$' | grep -c 'txpower_apply pre "\$CFG"')" = 2 ] &&
	pass "start(): set right before both wpa_supplicant starts" ||
	fail "start(): no pre-scan cap before start_wpa"
awk '/association complete; configuring IPv4/ { getline; print; exit }' "$script" |
	grep -q 'txpower_apply up "\$CFG"' &&
	pass "start(): set after the association" || fail "start(): not after the association"
awk '/if \[ "\$ap_up" -eq 1 \]; then/ { getline; print; exit }' "$script" |
	grep -q 'txpower_apply up "\$CFG"' &&
	pass "start(): set after the SoftAP came up" || fail "start(): not after the SoftAP start"
sed -n '/^net_dispatch()/,/^}/p' "$script" | grep -A9 '^			wifi_txpower)$' |
	grep -q 'txpower_apply live' &&
	pass "net_dispatch: wifi_txpower is applied live, no restart" ||
	fail "net_dispatch has no live wifi_txpower apply"

if [ "$fails" -eq 0 ]; then
	echo "PASS: S40network wifi_txpower"
else
	echo "FAIL: $fails checks failed" >&2
	exit 1
fi
