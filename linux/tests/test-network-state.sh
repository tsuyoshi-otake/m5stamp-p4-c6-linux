#!/bin/sh
# Exercise the real dispatch and command entry point in a private tree.
set -eu
s=$(pwd)/linux/m3-lab/rootfs-overlay/etc/init.d/S40network
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cd "$d"
sed -n '/^net_queued()/,/^}/p; /^net_drain()/,/^}/p; /^net_apply()/,/^}/p' "$s" > queue
cat > command <<'EOF'
. ./queue
NET_PENDING=./missing/pending
net_acquire() { return 1; }
net_note() { echo "$1" > note; }
EOF
sed -n '/^case "${1:-start}" in/,$p' "$s" | sed 's|/run/|./run/|g; s|/var/|./var/|g' >> command
mkdir run
: > run/.sta-wait
if sh command stop 2>err; then exit 1; fi
test -e run/.sta-wait
if sh command apply wifi_link 2>err; then exit 1; fi
grep -q 'cannot queue' note

# The holder must report failed dispatch, retain the request and unlock.
. ./queue
NET_PENDING=./pending
net_acquire() { return 0; }
net_note() { echo "$1" > note; }
net_unlock() { : > unlocked; }
net_dispatch() { return 9; }
if net_apply wifi_link; then exit 1; fi
test -e unlocked
grep -q 'failed while draining' note
grep -qx wifi_link pending.req.*

# A delayed lease clears the retry flag only once a valid address exists.
sed -n '/^net_dispatch()/,/^}/p; /^apply_wpa_hup()/,/^}/p' "$s" |
	sed 's|/run/|./run/|g' > dispatch
. ./dispatch
sta_authorized() { test -f linked; }
proc_running() { test -f client; }
ifconfig() { echo "inet addr:$ip"; }
run_dhcp() { echo started >> starts; test -f lease; }
sync_time() { echo sync >> calls; }
ssh_restart() { :; }
dhcp_failed() { :; }
: > client
: > linked
ip=0.0.0.0
net_dispatch wifi_link
test -e run/.sta-wait
ip=192.0.2.7
net_dispatch wifi_link
net_dispatch wifi_link
test ! -e run/.sta-wait
test ! -e starts
test "$(cat calls)" = sync

# Reconfigure the same file after a bad password. No real signals.
CONF=./station
: > station
echo "$CONF" > run/.es-wpa-conf
select_conf() { :; }
wpa_alive() { p=mock; }
kill() { test "$1" = -HUP; }
net_tick() { : > linked; }
rm -f client linked
: > run/.sta-wait
apply_wpa_hup
test -e run/.sta-wait
rm -f linked
: > lease
apply_wpa_hup
test ! -e run/.sta-wait
echo 'PASS: network state, retries and error propagation'
