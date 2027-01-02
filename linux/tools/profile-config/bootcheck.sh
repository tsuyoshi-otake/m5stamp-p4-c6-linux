#!/bin/sh
# Disposable emulator images only. The test uses a temporary loopback identity.
exec >/dev/ttyS0 2>/dev/null
fail() { echo "MB_FAIL loopback $1"; exit 1; }
# Accept both the historical respawn image and the PID 1 listener.
[ -f /run/.es-inetd-request ] || [ -f /run/.es-inetd-sup ] || fail init
[ "$(readlink /bin/sh)" = busybox ] || fail sh
[ ! -e /home/m5/.ssh/authorized_keys ] || fail existing
umask 077
ssh_failed=
key=/run/cfg-test-key
trap 'rm -f "$key" "$key.pub" /home/m5/.ssh/authorized_keys /run/cfg-local /run/cfg-remote /run/cfg-diag /run/cfg-save' EXIT
# shellcheck disable=SC1091
. /usr/lib/board/credentials.sh
es_log() { :; }
printf '1\n0\n2\n0\n0\n' | m5-config menu > /run/cfg-local || fail local
grep -q '== Wi-Fi ==' /run/cfg-local && grep -q '== System ==' /run/cfg-local || fail menu
# A pipe must never be treated as a local recovery console.
if grep -q 'Recovery (experimental)' /run/cfg-local; then fail recovery; fi
echo MB_LOCAL_OK
dropbearkey -t ed25519 -f "$key" | grep '^ssh-ed25519 ' > "$key.pub" || fail keygen
install_keys "$key.pub" || fail install
# shellcheck disable=SC2016
timeout 60 dbclient -y -i "$key" m5@127.0.0.1 '
	test "$SHELL" = /bin/sh || exit 10
	test -n "$SSH_CONNECTION" && echo has_connection
	test -n "$SSH_CLIENT" && echo has_client
	/usr/bin/m5-config get hostname >/dev/null || exit 11
	/usr/bin/m5-config list >/dev/null || exit 15
	printf "1\n0\n2\n0\n0\n" | /usr/bin/m5-config menu || exit 12
	if [ -r /etc/board/default-hostname ]; then
		/usr/bin/m5-config check-c6 /nonexistent 2>&1 | grep -q "use a local console" || exit 13
	fi
' </dev/null >/run/cfg-remote 2>/run/cfg-diag
rc=$?
if [ "$rc" != 0 ]; then
	ssh_failed=yes
	echo "MB_SSH_RC $rc"
	if grep -q 'Permission denied' /run/cfg-diag; then echo MB_DENIED; fi
	if grep -q 'not found' /run/cfg-diag; then echo MB_NOTFOUND; fi
	if grep -q 'Connection refused' /run/cfg-diag; then echo MB_REFUSED; fi
	if grep -q 'Usage:' /run/cfg-diag; then echo MB_USAGE; fi
fi
if [ "$rc" = 0 ]; then
	grep -q '== Wi-Fi ==' /run/cfg-remote && grep -q '== System ==' /run/cfg-remote || fail ssh_menu
	if grep -q 'Recovery (experimental)' /run/cfg-remote; then fail ssh_recovery; fi
	if grep -q has_client /run/cfg-remote; then echo MB_SSH_CLIENT; fi
	if grep -q has_connection /run/cfg-remote; then echo MB_SSH_CONNECTION; fi
	echo MB_SSH_OK
fi
# Change a single non-radio key on the disposable guest's drive.
if [ -e /run/.boot-nosave ]; then echo MB_NOSAVE; fi
if [ -e /run/.bootsync-ready ]; then echo MB_SYNC_READY; fi
m5-config set hostname cfg-guest >/run/cfg-save 2>&1
rc=$?
echo "MB_SAVE $rc"
if [ "$rc" = 0 ]; then
	[ "$(m5-config get hostname)" = cfg-guest ] || fail readback
	m5-config set hostname cfg-guest >/run/cfg-save 2>&1 || fail repeat
	grep -q 'no change' /run/cfg-save || fail noop
	echo MB_READBACK_OK
elif [ "$rc" = 1 ] && grep -q 'drive busy' /run/cfg-save && [ "$(usb-lun state)" = host-owned ]; then
	echo MB_BUSY
else
	fail unexpected_save_result
fi
[ ! -e /run/.boot-edit.lock ] && [ ! -e /run/.boot-reserve ] || fail lock
[ -z "$ssh_failed" ] || fail client
echo MB_DONE
