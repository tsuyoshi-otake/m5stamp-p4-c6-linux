#!/bin/sh
# Race regressions: retain the later request, detect a clock rollback,
# reject an interleaved snapshot, and guard ownership on late cleanup.
set -eu
root=$(cd "$(dirname "$0")/../m3-lab/rootfs-overlay" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
RUN_DIR=$d
BOOT_IMG=$d/boot.img
. "$root/usr/lib/board/boot-lock.sh"
img_hash() { HASH=$(cat "$1"); }
echo A > "$BOOT_IMG"
take_drive
origin_gen=0; origin_hash=A; new=B
echo B > "$d/img"; touch -t 202001011200 "$d/img"
publish_image "$d/img"
drop_drive
[ "$(cat "$REQUEST")" = 1 ]
[ "$(cat "$BOOT_IMG")" = B ]
take_drive
echo C > "$d/img"
if publish_image "$d/img"; then exit 1; fi
[ "$(cat "$BOOT_IMG")" = B ]
echo "$$ successor" > "$LOCK/pid"
drop_drive
[ "$(cat "$LOCK/pid")" = "$$ successor" ]
sed -n '/^read_generation()/,/^}/p' "$root/usr/sbin/bootsyncd" |
	sed "s|/run/.boot-wanted|$d/.boot-wanted|" > "$d/read"
. "$d/read"
SEQ="$d/seq"
echo 1 > "$SEQ"
if read_generation; then exit 1; fi
echo 2 > "$SEQ"; read_generation
[ "$CURRENT" = 2:1 ] && [ "$REQ_HASH" = B ] || exit 1
sed -n '/^net_drain()/,/^}/p;/^net_queued()/,/^}/p' "$root/etc/init.d/S40network" > "$d/drain"
. "$d/drain"
NET_PENDING=$d/pending
net_done() { :; }
net_unlock() { :; }
net_acquire() { :; }
net_dispatch() {
	echo "$*" >> "$d/applied"
	if [ "$1" = first ]; then echo second > "$NET_PENDING.req.2"; fi
}
echo first > "$NET_PENDING.req.1"
net_drain
[ "$(cat "$d/applied")" = "$(printf 'first\nsecond')" ]
sed -n '/^cfg_value()/,/^}/p' "$root/usr/sbin/bootsyncd" > "$d/cfg"
. "$d/cfg"
printf '\357\273\277  auto_reboot = no\r\nauto_reboot=yes\n' > "$d/conf"
cfg_value "$d/conf" auto_reboot
[ "$CFG_VALUE" = no ]
printf '# auto_reboot=no\nx=auto_reboot=no\nauto_reboot_extra=no\n\tauto_reboot \t= \tyes=1 \t' > "$d/conf"
cfg_value "$d/conf" auto_reboot
[ "$CFG_VALUE" = yes=1 ]
printf 'auto_reboot= \t\r\nauto_reboot=no\n' > "$d/conf"
cfg_value "$d/conf" auto_reboot
[ -z "$CFG_VALUE" ]
printf '# ignored\n\357\273\277auto_reboot=no\nauto reboot=yes\n' > "$d/conf"
CFG_VALUE=stale
if cfg_value "$d/conf" auto_reboot; then exit 1; fi
[ -z "$CFG_VALUE" ]
if cfg_value "$d/no-file" auto_reboot; then exit 1; fi
echo "PASS: generation, ownership, queue and config"

: > "$RUN_DIR/.bootsync-ready"
if save_result B 2>"$d/error"; then exit 1; fi
[ ! -s "$d/error" ]
echo "1 B" > "$RUN_DIR/.boot-ack"
save_result B
# Model a bound but disconnected gadget. Connected storage must never be
# detached by a settings command, even when the wait is interrupted.
sed -n '/^lun_file()/,/^}/p;/^drive_available()/,/^}/p;/^reserve_drive()/,/^}/p' \
	"$root/usr/lib/board/m5-config-write.sh" > "$d/reserve"
. "$d/reserve"
UDC_ROOT=$d/sys
g=$UDC_ROOT/udc0
back=$g/device/udc/udc0/gadget/lun0/file
mkdir -p "$g/device/udc/udc0/gadget/lun0"
echo "$BOOT_IMG" > "$back"
echo configured > "$g/state"
_nap() { return 1; }
sleep() { return 1; }
if reserve_drive; then exit 1; fi
[ "$(cat "$back")" = "$BOOT_IMG" ]
rm -rf "$RUN_DIR/.boot-reserve"
echo 'not attached' > "$g/state"
_nap() { : > "$RUN_DIR/.boot-reserve/ready"; }
reserve_drive
[ -z "$(cat "$back")" ]
echo "PASS: quiet wait and disconnected USB handoff"
