#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Disposable emulator only. Never print a setting, key, password or shadow line.
exec >/dev/ttyS0 2>/dev/null
fail() { echo "MB_FAIL $1"; echo MB_DONE; exit 1; }
# Accept both the historical respawn image and the PID 1 listener.
[ -f /run/.es-inetd-request ] || [ -f /run/.es-inetd-sup ] || fail init
[ ! -e /run/.boot-nosave ] && [ ! -e /run/.boot-staged ] || fail nosave
[ -s /run/.boot-flash-md5 ] && [ -s /run/.boot-processed ] || fail digest
[ -f /run/.bootsync-seen ] || fail seen
! grep -q ' /boot ' /proc/mounts || fail mount
for u in m5 root; do
	grep -q "^$u:"'[$]6[$]' /etc/shadow || fail account
done
for name in credentials.txt wpa_supplicant.conf config.txt; do
	[ "$(stat -c %a /tmp/"$name")" = 600 ] || fail mode
done
[ -f /run/autorun.log ] || fail autorun
echo MB_PRIVATE_OK
if [ "$(m5-config get hostname)" = cfg-roundtrip ]; then
	[ ! -e /run/.es-creds-new ] || fail regenerated
	n=0
	while [ ! -s /tmp/.s05-ran ] && [ "$n" -lt 15 ]; do sleep 1; n=$((n+1)); done
	[ "$(cat /tmp/.s05-ran)" = 1000 ] || fail autorun_uid
	echo MB_REBOOT_READ_OK
	echo MB_DONE
	exit 0
fi
sleep 2
umask 077
m5-config set hostname cfg-roundtrip >/run/cfg-save 2>&1 || fail save
grep -q 'saved to flash' /run/cfg-save || fail ack
[ "$(m5-config get hostname)" = cfg-roundtrip ] || fail readback
# Stamp P4 exposes its FAT via USB. boot-edit must refuse a second writer.
for controller in /sys/class/udc/*; do
	[ -e "$controller" ] || continue
	if boot-edit --ls >/run/s05-save 2>&1; then fail concurrent; fi
	grep -q 'this board has a USB drive' /run/s05-save || fail owner
	[ "$(cat /tmp/.s05-ran)" = 1000 ] || fail initial_uid
	echo MB_SAVED
	echo MB_DONE
	exit 0
done
printf '%s\n' 'id -u > /tmp/.s05-ran' | boot-edit --put main.sh >/run/s05-save 2>&1 || fail edit
grep -q 'saved to flash' /run/s05-save || fail edit_ack
echo MB_SAVED
echo MB_DONE
