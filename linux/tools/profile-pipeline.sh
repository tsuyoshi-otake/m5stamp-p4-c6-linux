#!/bin/sh
# Run on the serial console. Leave existing Wi-Fi settings intact.
# sh profile-pipeline.sh /tmp/check-pipeline.sh [rounds] [load|idle]
set -e
script=$1
rounds=${2:-120}
mode=${3:-load}
case "$rounds" in ''|0|*[!0-9]*) exit 2 ;; esac
case "$mode" in load|idle) ;; *) exit 2 ;; esac
[ -r "$script" ] || exit 2
dir=$(mktemp -d /tmp/pipe-profile.XXXXXX) || exit 1
case "$dir" in /tmp/pipe-profile.??????) [ -d "$dir" ] || exit 1 ;; *) exit 1 ;; esac
pad=
worker=
cleanup() {
	if [ -n "$worker" ]; then
		kill "$worker" 2>/dev/null || :
		wait "$worker" 2>/dev/null || :
	fi
	[ -z "$pad" ] || rm -f "$pad"
	rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

# Sample setup separately. Use only shell builtins while taking counters.
sample() {
	read now rest </proc/uptime
	echo "phase $1 $now"
	while read key val rest; do
		case "$key" in
			pgscan_direct|allocstall_normal|oom_kill|pgscan_kswapd) echo "$key $val" ;;
		esac
	done </proc/vmstat
	while read key val rest; do
		case "$key" in MemAvailable:|Slab:|Cached:) echo "$key $val" ;; esac
	done </proc/meminfo
	while read key val rest; do
		case "$key" in largest_free|alloc_fail|user_denied|used) echo "$key $val" ;; esac
	done </sys/kernel/board/nommu_pool
	while read irq a b rest; do
		case "$rest" in *dw-mci*) echo "mmc $irq $a $b" ;; esac
	done </proc/interrupts
	while read key a b rest; do
		case "$key" in NET_RX:|TASKLET:) echo "$key $a $b" ;; esac
	done </proc/softirqs
	while read key rest; do
		[ "$key" != wlan0: ] || echo "wlan0 $rest"
	done </proc/net/dev
}

sample start
if [ "$mode" = load ]; then
	pad=$(mktemp /run/pipe-profile.XXXXXX) || { pad=; exit 1; }
	case "$pad" in /run/pipe-profile.??????) [ -f "$pad" ] || exit 1 ;; *) pad=; exit 1 ;; esac
	dd if=/dev/zero of="$dir/fill" bs=1024 count=1408 2>/dev/null
	sample ramdisk
	dd if=/dev/zero of="$pad" bs=1024 count=288 2>/dev/null
	sample ramfs
	sync
	sample synced
	yes >/dev/null </dev/null 2>&1 &
	worker=$!
fi
sample ready
i=0
while [ "$i" -lt "$rounds" ]; do
	read before rest </proc/uptime
	sh "$script" 1 >/dev/null || exit 1
	read after rest </proc/uptime
	i=$((i+1))
	echo "round $i $before $after"
	if [ "$i" -eq 1 ]; then sample first; fi
done
sample end
if [ -n "$worker" ]; then kill -0 "$worker"; fi
echo "PASS $i"
