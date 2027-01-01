#!/bin/sh
# Test image only. Add ::once:/bin/sh /probe 65 50 to /etc/inittab.
# Arguments are warm-up and observation time in guest seconds.
set -e
warm=${1-65}
seconds=${2-50}
fail() { echo "IDLE error $1" >&2; exit 1; }
number() { case "$1" in ''|*[!0-9]*) return 1 ;; esac; return 0; }
[ "$#" -le 2 ] && number "$warm" && number "$seconds" &&
	[ "$warm" -le 86400 ] && [ "$seconds" -ge 1 ] && [ "$seconds" -le 86400 ] ||
	fail 'usage: sh /probe [warm-up [seconds]]'
if [ -c /dev/ttyGS1 ]; then exec >/dev/ttyGS1 2>&1; fi

# Like watchdog-feed, use a private FIFO opened for reading and writing.
# Check read -t on a readable file before trusting it to wait on the FIFO.
fifo=/run/.idle-tick.$$
method=sleep-fallback
if read -r -t 1 unused 2>/dev/null < /proc/uptime && mkfifo -m 600 "$fifo" 2>/dev/null; then
	method=fifo
	trap 'rm -f "$fifo"' EXIT
fi
pause() {
	if [ "$1" -gt 0 ]; then
		if [ "$method" = fifo ]; then
			read -r -t "$1" unused 0<> "$fifo" 2>/dev/null || :
		else
			sleep "$1"
		fi
	fi
}

# /proc/stat can report zero busy ticks even when a daemon wakes often.
# Collect per-task scheduler time in ms outside the system-wide interval.
# Omit this optional row on kernels that do not expose the fields.
scheduler() {
	local metric delim value runtime switches
	[ -r "/proc/$1/sched" ] || return 0
	runtime= switches=
	while read -r metric delim value; do
		case "$metric" in
			se.sum_exec_runtime) runtime=$value ;;
			nr_switches) switches=$value ;;
		esac
		if [ -n "$runtime" ] && [ -n "$switches" ]; then
			case "$runtime" in *[!0-9.]*) return 0 ;; esac
			number "$switches" || return 0
			echo "IDLE $phase sched $1 $2 $runtime $switches"
			break
		fi
	done < "/proc/$1/sched" 2>/dev/null || :
	return 0
}

# Never print cmdline, environment, or arbitrary process names. Ignore
# kernel threads. Scan outside the CPU interval. Field 23 is vsize in
# bytes; RSS is zero on this NOMMU build. The pool adjustment is an
# estimate, valid when this probe's mappings are all in the pool.
memory() {
	phase=$1
	own=0
	sum=0
	for file in /proc/[0-9]*/stat; do
		read -r pid tail 2>/dev/null < "$file" || continue
		number "$pid" || continue
		# comm may contain spaces or parentheses. Field 3 follows the last ') '.
		fields=${tail##*) }
		[ "$fields" != "$tail" ] || continue
		set -- $fields
		[ "$#" -ge 21 ] || continue
		shift 20
		size=$1
		number "$size" && [ "$size" -gt 0 ] || continue
		case "${tail%% *}" in
			'(init)'|'(sh)'|'(syslogd)'|'(mdnsd)'|'(console-wait)'|'(respawn)'|'(inetd)'|'(udhcpc)'|'(udhcpd)'|'(bootsyncd)'|'(S40network)')
				name=${tail%% *} ;;
			*) name='(other)' ;;
		esac
		if [ "$pid" = "$$" ]; then own=$size; name='(probe)'; fi
		sum=$((sum+size))
		echo "IDLE $phase process $pid $name $size"
		if [ "$pid" != "$$" ]; then scheduler "$pid" "$name"; fi
	done
	[ "$own" -gt 0 ] || fail 'missing probe vsize'
	used=
	available=
	while read -r key value rest; do
		case "$key" in
			used) used=$value ;;
			total|largest_free|alloc_fail|fallback|user_denied|system_alloc_fail)
				echo "IDLE $phase pool $key $value" ;;
		esac
	done < /sys/kernel/board/nommu_pool
	while read -r key value rest; do
		if [ "$key" = MemAvailable: ]; then available=$value; break; fi
	done < /proc/meminfo
	number "$used" && [ "$used" -ge "$own" ] && number "$available" || fail 'missing memory counters'
	wlan=absent
	if [ -e /sys/class/net/wlan0/ifindex ]; then wlan=present; fi
	echo "IDLE $phase pool used $used"
	echo "IDLE $phase probe_vsize $own"
	echo "IDLE $phase used_without_probe $((used-own))"
	echo "IDLE $phase vsize_without_probe $((sum-own))"
	echo "IDLE $phase MemAvailable $available kB"
	echo "IDLE $phase wlan0 $wlan"
}

# Keep both snapshots in the same shell. No logging or process scans
# between the two reads of /proc/stat. CPU counters are in USER_HZ.
snapshot() {
	all= core0= core1= ctxt= processes=
	read -r up idle < /proc/uptime
	while read -r key value; do
		case "$key" in
			cpu) all=$value ;;
			cpu0) core0=$value ;;
			cpu1) core1=$value ;;
			ctxt) ctxt=$value ;;
			processes) processes=$value; break ;;
		esac
	done < /proc/stat
	[ -n "$all" ] && [ -n "$core0" ] && [ -n "$core1" ] &&
		number "$ctxt" && number "$processes" || fail 'missing CPU counters'
	sample="IDLE $1 uptime $up $idle
IDLE $1 cpu $all
IDLE $1 cpu0 $core0
IDLE $1 cpu1 $core1
IDLE $1 ctxt $ctxt
IDLE $1 processes $processes"
}
echo "IDLE start $$ warmup $warm seconds $seconds wait $method"
pause "$warm"
memory before
snapshot before
before=$sample
pause "$seconds"
snapshot after
printf '%s\n' "$before" "$sample"
memory after
echo IDLE_SAMPLE_COMPLETE
