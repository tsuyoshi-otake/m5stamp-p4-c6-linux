#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Disposable emulated guest only. Never print keys or command output.
exec >/dev/ttyGS1 2>/dev/null
umask 077
echo
fail() { echo "SSH_TEST FAIL $1"; echo SSH_TEST_DONE; exit 1; }
svc=/etc/init.d/S85ssh
req=/run/.es-inetd-request
host=/run/dropbear_ed25519_host_key
expected=1
if [ "$1" = baseline ]; then
	read -r expected </run/.es-inetd-sup || fail baseline
	[ "$expected" -gt 1 ] || fail supervisor
else
	[ -s "$req" ] && [ ! -e /run/.es-inetd-sup ] || fail request
	[ "$(stat -c %a "$req")" = 600 ] || fail mode
	[ ! -d /run/.es-ssh.lock ] || fail lock
fi
find_listener() {
	id=
	for path in /proc/[0-9]*/stat; do
		read -r child comm state parent rest <"$path" || continue
		[ "$comm" = '(inetd)' ] || continue
		[ "$parent" = "$expected" ] && [ "$child" -gt 1 ] || fail parent
		[ -z "$id" ] || fail duplicate
		id=$child
	done
}
listen() { grep -q ':0016 .* 0A ' /proc/net/tcp; }
wait_listener() {
	n=0
	while [ "$n" -lt 70 ]; do
		find_listener
		if [ -n "$id" ] && listen; then return; fi
		usleep 65000
		n=$((n+1))
	done
	fail no_listener
}
stop() {
	"$svc" stop >/dev/null || fail stop
	sleep 3
	find_listener
	[ -z "$id" ] && [ ! -f "$req" ] && ! listen || fail stopped
}
banner() { timeout 8 nc 127.0.0.1 22 </dev/null | grep -q '^SSH-2.0-dropbear'; }
wait_listener
echo "SSH_TEST parent pass"
banner || fail banner
first=$id
kill -HUP 1
sleep 1
wait_listener
[ "$id" = "$first" ] || fail reload
for ntry in 1 2; do
	old=$id
	read -r before unused </proc/uptime
	kill -KILL "$old" || fail signal
	usleep 250000
	kill -HUP 1
	sleep 1
	find_listener
	[ -z "$id" ] && [ ! -d "/proc/$old" ] || fail backoff
	wait_listener
	read -r after unused </proc/uptime
	[ "$id" != "$old" ] || fail retry
	echo "SSH_TEST retry $before $after"
done
if [ "$1" = baseline ]; then
	echo "SSH_TEST baseline pass"
	echo SSH_TEST_DONE
	exit 0
fi
stop
"$svc" restart >/dev/null || fail ensure
sleep 1
find_listener
[ -z "$id" ] || fail unrequested
echo "SSH_TEST stop pass"
mkdir /run/failkey || fail mkdir
printf '#!/bin/sh\nexit 1\n' >/run/failkey/dropbearkey
chmod 700 /run/failkey/dropbearkey
mv "$host" /run/private-test || fail move
if PATH="/run/failkey:$PATH" "$svc" start >/dev/null; then fail keygen_status; fi
mv /run/private-test "$host" || fail restore
[ ! -e "$req" ] && ! listen || fail keygen
echo "SSH_TEST keygen_fail pass"
"$svc" start >/dev/null &
p=$!
"$svc" start >/dev/null || fail parallel
wait "$p" || fail parallel_wait
[ ! -d /run/.es-ssh.lock ] || fail lock
wait_listener
banner || fail reconnect
echo "SSH_TEST concurrent pass"
stop
# A temporary guest-only identity tests key-only mode through loopback.
[ ! -e /home/m5/.ssh/authorized_keys ] || fail existing
key=/run/test-key
. /usr/lib/board/credentials.sh
es_log() { :; }
dropbearkey -t ed25519 -f "$key" | grep '^ssh-ed25519 ' > "$key.pub" || fail identity
install_keys "$key.pub" || fail install
echo ssh_password_auth=no >/run/test-config
mount -o bind /run/test-config /tmp/config.txt || fail bind
"$svc" start >/dev/null || fail keys
[ ! -d /run/.es-ssh.lock ] || fail lock
wait_listener
grep -qx keys "$req" && grep -q 'dropbear -s -i -g' /run/inetd.conf || fail keys_mode
for session in 1 2; do
	timeout 25 dbclient -y -i "$key" m5@127.0.0.1 'echo SSH_LOCAL_OK' </dev/null >/run/session ||
		fail loopback
	grep -qx SSH_LOCAL_OK /run/session || fail response
done
rm -f "$key" "$key.pub" /home/m5/.ssh/authorized_keys /run/session
umount /tmp/config.txt || fail unmount
echo "SSH_TEST keys pass"
echo SSH_TEST_DONE
