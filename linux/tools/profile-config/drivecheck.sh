#!/bin/sh
# Disposable Stamp guest. Compare the unmodified daemon and LUN handoff.
exec >/dev/ttyS0 2>/dev/null
echo MB_DRIVE
sleep 2
state() {
	case "$(usb-lun state 2>/dev/null)" in
		host-owned) echo MB_HOST ;;
		device-owned) echo MB_BOARD ;;
		*) echo MB_NO_LUN ;;
	esac
	for u in /sys/class/udc/*; do
		read -r line < "$u/state" || continue
		case "$line" in
			"not attached") echo MB_DETACHED ;;
			configured) echo MB_CONFIGURED ;;
			*) echo MB_ATTACHED ;;
		esac
	done
}
for cmd in /usr/bin/m5-config /usr/lib/board/m5-config-legacy;do
	state
	"$cmd" set hostname cfg-check >/run/obs 2>&1
	rc=$?
	echo "MB_RC $rc"
	[ "$rc" = 1 ] && grep -q "drive busy" /run/obs || { echo MB_FAIL_owner; exit 1; }
	grep -q "safely eject the drive on the PC" /run/obs && echo MB_ASK_EJECT
	grep -q "drive busy" /run/obs && echo MB_BUSY
	grep -q "no change" /run/obs && echo MB_NO_CHANGE
	[ "$(m5-config get hostname)" = cfg-check ] && echo MB_APPLIED
	[ ! -e /run/.boot-edit.lock ] && [ ! -e /run/.boot-reserve ] || { echo MB_FAIL_lock; exit 1; }
done
state
echo MB_DONE
