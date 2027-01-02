#!/bin/sh
# Disposable guest only, separate from the full-init run.
set -e
trap 'echo "MB_EXIT $?"' EXIT
[ ! -e /run/.bootsync-ready ] && [ ! -e /tmp/boot.img ] || exit 2
mkdir -p /tmp/mnt /tmp/udc
export RUN_SYSTEM_CLASS_UDC_ROOT=/tmp/udc M5CFG_SAVE_WAIT=0 M5CFG_APPLY_WAIT=0
cp /etc/board/boot-template.img /tmp/boot.img
cp /fixture /tmp/config.txt
rc=0
printf 'test-board\n' | m5-config set hostname - >/dev/null 2>&1 || rc=$?
[ "$rc" = 3 ]
echo MB_UNCONFIRMED_OK
mount -t vfat -o loop,ro /tmp/boot.img /tmp/mnt
cp /tmp/mnt/config.txt /tmp/config.txt
umount /tmp/mnt
[ "$(m5-config get hostname)" = test-board ]
m5-config set hostname test-board >/tmp/repeat
grep -q 'no change' /tmp/repeat
echo MB_REMOUNT_NOOP_OK
echo simulated >/run/.boot-nosave
rc=0
m5-config set hostname test-two >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ]
[ ! -e /run/.boot-edit.lock ] && [ ! -e /run/.boot-reserve ] || exit 1
echo MB_NOSAVE_OK
rm -f /run/.boot-nosave
sh /profile settings /fixture
echo MB_SETTINGS_OK
sh /profile batch /previous
echo MB_BATCH_OK
PROFILE_M5_CONFIG=/previous sh /profile settings /fixture
echo MB_LEGACY_OK
