#!/bin/sh
# Only included in a disposable emulator's boot image.
exec >/dev/ttyS0 2>/dev/null
fail() { echo "MB_FAIL $1"; exit 1; }
# Accept both the historical respawn image and the PID 1 listener.
[ -f /run/.es-inetd-request ] || [ -f /run/.es-inetd-sup ] || fail init
[ ! -e /run/.boot-nosave ] || fail nosave
umask 077
sleep 2
if [ "$(m5-config get hostname)" = cfg-roundtrip ]; then
	echo MB_REBOOT_READ_OK
	echo MB_DONE
	exit 0
fi
for u in /sys/class/udc/*; do
	read -r line < "$u/state" || continue
	if [ "$line" = "not attached" ]; then echo MB_DETACHED; else echo MB_ATTACHED; fi
done
m5-config set hostname cfg-roundtrip >/run/cfg-save 2>&1
rc=$?
echo "MB_SAVE $rc"
if [ "$rc" != 0 ]; then
	grep -q 'drive busy' /run/cfg-save && echo MB_BUSY
	grep -q 'safely eject the drive' /run/cfg-save && echo MB_EJECT_REQUEST
	fail save
fi
grep -q 'saved to flash' /run/cfg-save || fail ack
[ "$(m5-config get hostname)" = cfg-roundtrip ] || fail readback
[ ! -e /run/.boot-edit.lock ] && [ ! -e /run/.boot-reserve ] || fail lock
echo MB_SAVED
echo MB_DONE
