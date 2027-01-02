#!/bin/sh
# Disposable emulator image only. No keys or remote output on the console.
exec >/dev/ttyS0 2>/dev/null
fail() { echo "MB_FAIL loopback $1"; exit 1; }
[ -f /run/m5sh ] || fail selector
# Accept both the historical respawn image and the PID 1 listener.
[ -f /run/.es-inetd-request ] || [ -f /run/.es-inetd-sup ] || fail init
[ "$(readlink /bin/sh)" = busybox ] || fail sh
[ ! -e /home/m5/.ssh/authorized_keys ] || fail existing
umask 077
key=/run/m5sh-test-key
trap 'rm -f "$key" "$key.pub" /home/m5/.ssh/authorized_keys' EXIT
# shellcheck disable=SC1091
. /usr/lib/board/credentials.sh
es_log() { :; }
dropbearkey -t ed25519 -f "$key" | grep '^ssh-ed25519 ' > "$key.pub" || fail keygen
install_keys "$key.pub" || fail install
echo MB_KEYS_OK
# Use a one-boot host key and a one-boot client identity on loopback.
# shellcheck disable=SC2016
timeout 25 dbclient -y -i "$key" m5@127.0.0.1 'echo "M5ssh:$SHELL"; echo $((11+12))' </dev/null >/run/m5sh-test-result ||
	fail client
grep -qx 'M5ssh:/bin/sh' /run/m5sh-test-result || fail shell
grep -qx 23 /run/m5sh-test-result || fail command
echo MB_SSH_OK
echo MB_DONE
