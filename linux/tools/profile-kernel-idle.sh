#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run under the normal init. All output is delayed until after the window.
set -e
warm=${1:-180}
window=${2:-50}
case "$warm:$window" in *[!0-9:]*|*:*:*) exit 2 ;; esac
[ "$warm" -ge 0 ] && [ "$window" -gt 0 ] || exit 2

snapshot() {
	read -r up _ < /proc/uptime
	irq0=0 irq1=0 ipi0=0 ipi1=0 timers=0
	while read -r tag left right name; do
		case "$tag $name" in
			*esp32p4-systimer*)
				irq0=$((irq0+left)) irq1=$((irq1+right))
				timers=$((timers+1)) ;;
			IPI*:*)
				ipi0=$((ipi0+left)) ipi1=$((ipi1+right)) ;;
		esac
	done < /proc/interrupts
	[ "$timers" -eq 2 ] || return 1
	read -r key ticks < /proc/stat
	[ "$key" = cpu ] || return 1
	sample="K $1 uptime $up
K $1 systimer $irq0 $irq1
K $1 ipi $ipi0 $ipi1
K $1 ticks $ticks"
	while read -r key val _; do
		case "$key" in
			ctxt|softirq)
				sample="$sample
K $1 $key $val" ;;
		esac
	done < /proc/stat
	if [ -r /proc/softirqs ]; then
		while read -r kind left right rest; do
			case "$kind" in
				TIMER:|NET_RX:|NET_TX:|BLOCK:|RCU:|HRTIMER:)
					sample="$sample
K $1 soft_${kind%:} $left $right" ;;
			esac
		done < /proc/softirqs
	fi
	while read -r key val _; do
		case "$key" in
			MemTotal:|MemFree:|MemAvailable:|Slab:|SReclaimable:|SUnreclaim:|KernelStack:)
				sample="$sample
K $1 ${key%:} $val" ;;
		esac
	done < /proc/meminfo
	while read -r key val _; do
		case "$key" in
			scan[01]_region|scan[01]_used|scan[01]_largest|used|largest_free|user_denied|system_alloc_fail|fallback)
				sample="$sample
K $1 $key $val" ;;
		esac
	done < /sys/kernel/board/nommu_pool
	zbb=0 zba=0
	while read -r key colon value; do
		case "$key $colon ${value}_" in
			"isa : "*_zbb_*) zbb=$((zbb+1)) ;;
		esac
		case "$key $colon ${value}_" in
			"isa : "*_zba_*) zba=$((zba+1)) ;;
		esac
	done < /proc/cpuinfo
	wlan=0
	[ ! -d /sys/class/net/wlan0 ] || wlan=1
	sample="$sample
K $1 zbb $zbb
K $1 zba $zba
K $1 wlan $wlan
K $1 fifo $method"
	if [ -r /proc/p4_service ]; then
		while read -r hart vector data; do
			sample="$sample
K $1 service_${hart}_${vector} $data"
		done < /proc/p4_service
	fi
	loops=0
	for path in /sys/block/loop[0-9]*; do
		[ -d "$path" ] || continue
		loops=$((loops+1))
		if read -r requests < "$path/queue/nr_requests"; then
			sample="$sample
K $1 ${path##*/}_requests $requests"
		fi
	done
	sample="$sample
K $1 loops $loops"
	for key in rx_rereads rx_deferrals rx_exhausted rx_reused rx_saved_bytes tx_waits tx_us retry_waits retry_us queue_bytes queue_depth queue_peak_bytes queue_peak_depth; do
		param=/sys/module/esp32_sdio/parameters/$key
		if [ -r "$param" ] && read -r val < "$param"; then
			sample="$sample
K $1 $key $val"
		fi
	done
}

# One blocked read, no periodic polling or extra processes during the sample.
pipe=/run/.kernel-idle-$$
method=0
# shellcheck disable=SC3045
if read -r -t 1 _unused 2>/dev/null < /proc/uptime && mkfifo -m 600 "$pipe" 2>/dev/null; then
	method=1
	trap 'rm -f "$pipe"; echo K_END' EXIT
fi
pause() {
	if [ "$1" -gt 0 ]; then
		# BusyBox ash supports timed reads on the target.
		if [ "$method" = 1 ]; then
			# shellcheck disable=SC3045
			read -r -t "$1" _unused 0<> "$pipe" || :
		else
			sleep "$1"
		fi
	fi
}
pause "$warm"
snapshot before
first=$sample
pause "$window"
snapshot after
printf '%s\n' "$first" "$sample"
