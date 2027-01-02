#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Isolated guest only, including cache eviction and the memory pressure test.
exec >/dev/ttyGS1 2>/dev/null
set -e
echo
trap 'echo FS_DONE' EXIT
echo 'FS enter'
cp /profile-pipeline.sh /tmp/profile-pipeline.sh
cp /check-pipeline.sh /tmp/check-pipeline.sh
snapshot() {
	read -r now rest </proc/uptime
	read -r cpu usr nice sys idle io irq soft steal rest </proc/stat
	echo "FS $1 $now $((usr+nice+sys+irq+soft+steal))"
}
echo "FS copied"
low=$(cat /proc/sys/vm/min_free_kbytes)
ra=$(cat /sys/class/block/mtdblock0/queue/read_ahead_kb)
echo "FS settings $low $ra"
for op in config sysinfo; do
	sync
	echo 3 > /proc/sys/vm/drop_caches
	snapshot "$op"
	count=0
	while [ "$count" -lt 11 ]; do
		if [ "$op" = config ]; then
			m5-config get hostname >/tmp/result || { echo "FS configerror"; exit 1; }
		else
			sysinfo >/tmp/result
		fi
		[ -s /tmp/result ] || { echo "FS empty"; exit 1; }
		count=$((count+1))
		if [ "$count" -eq 1 ]; then snapshot first; fi
	done
	snapshot warm
done
for mode in idle load; do
	echo "FS mode $mode"
	snapshot begin
	io=
	if [ -r /sys/class/block/mtdblock0/stat ]; then io=io;fi
	sh /tmp/profile-pipeline.sh /tmp/check-pipeline.sh 120 "$mode" "$io"
	snapshot finished
done
echo FS_PASS
