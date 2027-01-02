#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Only the temporary ROOT=/tmp/board builds. No access to gadget or flash.
set -e
umask 077
cd /tmp
trap 'echo BW_DONE' EXIT
for version in old new zbb; do
	echo "BW start $version"
	mkdir -p board/tmp board/run board/etc/init.d board/usr/sbin \
		board/sys/class/udc/u/device/udc/u/gadget/lun0 \
		board/sys/module/usb_f_mass_storage/parameters
	lun=board/sys/class/udc/u/device/udc/u/gadget/lun0/file
	seq=board/sys/module/usb_f_mass_storage/parameters/write_seq
	echo /tmp/board/tmp/boot.img > "$lun"
	echo 0 > "$seq"
	echo first > board/tmp/boot.img
	touch -r board/tmp/boot.img board/run/.bootsync-seen
	cat >board/etc/init.d/S40network <<'SH'
#!/bin/sh
read -r t ignored </proc/uptime
[ "$*" = "apply wifi_link" ] || exit 3
echo "$t" > /tmp/link
SH
	chmod 755 board/etc/init.d/S40network
	cat >board/usr/sbin/bootsyncd <<'SH'
read -r t ignored </proc/uptime
echo "$*" >> /tmp/jobs
case "$1 $2 $3" in
	"--save settle 2:1") echo "$t" >/tmp/settle ;;
	"--save eject 4:1") echo "$t" >/tmp/eject ;;
	"--return 1 ") echo /tmp/board/tmp/boot.img > /tmp/board/sys/class/udc/u/device/udc/u/gadget/lun0/file
		echo ok >/tmp/returned ;;
	*) exit 2 ;;
esac
SH
	"/check-$version" >/tmp/log 2>&1 &
	pid=$!
	await_file() {
		n=0
		while [ ! -e "$1" ]; do
			kill -0 "$pid" && [ "$n" -lt 80 ] || exit 1
			usleep 75000
			n=$((n+1))
		done
	}
	stamp() { read -r start ignored </proc/uptime; }
	result() {
		read -r finish < "$1"
		echo "BW $version $1 $start $finish"
	}
	await_file board/run/.bootsync-ready
	usleep 180000
	echo 'apply wifi_link' > req
	stamp
	mv req board/run/.es-netreq
	await_file link
	result link
	echo 1 > "$seq"
	echo writing >> board/tmp/boot.img
	echo 1 > req
	mv req board/run/.boot-request
	sleep 4
	[ ! -e jobs ] && [ -f board/run/.bootsync-pending ] || exit 1
	echo 2 > "$seq"
	stamp
	echo complete >> board/tmp/boot.img
	await_file settle
	result settle
	usleep 180000
	echo 4 > "$seq"
	stamp
	: > "$lun"
	: >> board/tmp/boot.img
	await_file returned
	result eject
	[ "$(wc -l < jobs)" -eq 3 ] || exit 1
	kill -TERM "$pid"
	wait "$pid"
	echo "BW pass $version"
	rm -rf board log jobs link settle eject returned
done
echo BW_OK
