#!/bin/sh
# Synthetic procfs/sysfs. Never inspect the host's process table or consoles.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed 's|/proc/|./proc/|g; s|/sys/|./sys/|g; s|/run/|./run/|g; s|/dev/ttyGS1|./ttyGS1|g' \
	linux/tools/profile-idle.sh > "$tmp/probe"
cd "$tmp"
mkdir -p proc/1 proc/2 proc/3 run sys/kernel/board sys/class/net
cat > fixture <<'SH'
set -eu
mkdir -p "proc/$$"
statline() {
	echo "$1 ($2) S 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 $3 0" > "proc/$1/stat"
}
statline 1 init 8192
statline 2 kthreadd 0
statline 3 'private ) process' 4096
statline "$$" sh 16384
echo 'secret-argument' > proc/3/cmdline
echo 'se.sum_exec_runtime : private' > proc/3/sched
echo 'nr_switches : 1' >> proc/3/sched
echo 'se.sum_exec_runtime : 2.123456' > proc/1/sched
echo 'nr_switches : 11' >> proc/1/sched
counters() {
	echo "$1.00 8.00" > proc/uptime
	{
		echo "cpu  1 0 2 $2 0 0 0 0 0 0"
		echo 'cpu0 1 0 1 400 0 0 0 0 0 0'
		if [ -z "${MISSING:-}" ]; then echo 'cpu1 0 0 1 400 0 0 0 0 0 0'; fi
		echo "ctxt $3"
		echo 'processes 20'
	} > proc/stat
	printf 'total 10485760\nused %s\n' "$4" > sys/kernel/board/nommu_pool
	printf 'MemFree: 12 kB\nMemAvailable: 24 kB\n' > proc/meminfo
}
counters 4 800 19 28672
if [ -z "${REAL_FIFO:-}" ]; then
	mkfifo() { return 1; }
	sleep() {
		[ "$1" = 60 ] || exit 1
		counters 64 12800 29 32768
		printf 'nr_switches : 15\nse.sum_exec_runtime : 2.923456\n' > proc/1/sched
		mkdir -p sys/class/net/wlan0
		echo 2 > sys/class/net/wlan0/ifindex
	}
fi
. ./probe
SH
sh fixture 0 60 > out
grep -q 'wait sleep-fallback$' out
grep -Fxq 'IDLE before sched 1 (init) 2.123456 11' out
grep -Fxq 'IDLE after sched 1 (init) 2.923456 15' out
[ "$(grep -c ' sched ' out)" = 2 ]
grep -qx 'IDLE before uptime 4.00 8.00' out
grep -qx 'IDLE after uptime 64.00 8.00' out
grep -qx 'IDLE before cpu 1 0 2 800 0 0 0 0 0 0' out
grep -qx 'IDLE after cpu 1 0 2 12800 0 0 0 0 0 0' out
grep -qx 'IDLE before ctxt 19' out
grep -qx 'IDLE after ctxt 29' out
grep -qx 'IDLE before used_without_probe 12288' out
grep -qx 'IDLE after used_without_probe 16384' out
grep -qx 'IDLE before wlan0 absent' out
grep -qx 'IDLE after wlan0 present' out
for phase in before after; do
	for key in cpu0 cpu1; do grep -q "^IDLE $phase $key " out; done
	grep -qx "IDLE $phase processes 20" out
	grep -qx "IDLE $phase process 3 (other) 4096" out
	grep -qx "IDLE $phase vsize_without_probe 12288" out
	grep -qx "IDLE $phase MemAvailable 24 kB" out
done
if grep -Eq 'private|secret|kthreadd' out; then exit 1; fi
grep -qx IDLE_SAMPLE_COMPLETE out
for bad in -1 0 foo 90000; do
	if sh fixture 0 "$bad" > out 2>&1; then exit 1; fi
done
if MISSING=1 sh fixture 0 60 > out 2>&1; then exit 1; fi
if grep -q IDLE_SAMPLE_COMPLETE out; then exit 1; fi
rm -f proc/1/sched proc/3/sched
if command -v bash >/dev/null; then
	REAL_FIFO=1 bash fixture 0 1 > out
	grep -q 'wait fifo$' out
	grep -qx IDLE_SAMPLE_COMPLETE out
	[ -z "$(ls -A run)" ]
fi
echo 'PASS idle counters and NOMMU accounting'
