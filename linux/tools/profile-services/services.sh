#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test-only. Run in a disposable P4 guest, never on a live board.
# Run only in the disposable P4 test image, after the idle window.
[ -e /sys/kernel/board/nommu_pool ] || exit 2
exec >/dev/ttyGS1 2>&1
fail() { echo "SVC FAIL $1"; exit 1; }
find_pid() {
 found=
 for f in /proc/[0-9]*/comm; do
  read -r nm <"$f" 2>/dev/null || continue
  if [ "$nm" = "$1" ]; then
   [ -z "$found" ] || fail "duplicate-$1"
   found=${f%/comm}
   found=${found##*/}
  fi
 done
 [ -n "$found" ]
}
pid_for() {
 find_pid "$1" || fail "missing-$1"
}
sample() {
 while read -r key colon val; do
  case "$key" in
   se.sum_exec_runtime) ms=$val;;
   nr_switches) echo "SVC $1 $2 $ms $val"; return;;
  esac
 done <"/proc/$2/sched"
 fail "no-sched-$1"
}
listener() { grep -q ':0016 .* 0A ' /proc/net/tcp; }
banner() { timeout 8 nc 127.0.0.1 22 </dev/null | grep -q '^SSH-2.0-dropbear'; }
# The once job may run before PID 1 has launched the listener. After a
# crash allow its two-second backoff, and wait for the actual listening socket.
wait_listener() {
 previous=${1:-}
 tries=0
 while :; do
  [ ! -e /run/.es-inetd-sup ] && [ ! -L /run/.es-inetd-sup ] || fail stale-supervisor
  if [ -f /run/.es-inetd-request ] && [ ! -e /run/.es-inetd-stopped ] &&
     find_pid inetd && [ "$found" != "$previous" ] && listener; then
   read -r p name state ppid rest <"/proc/$found/stat" || fail listener-stat
   [ "$p" = "$found" ] && [ "$name" = '(inetd)' ] && [ "$ppid" = 1 ] || fail supervision
   case "$state" in Z|X|x) fail zombie ;; esac
   return 0
  fi
  [ "$tries" -lt 5 ] || fail listener-timeout
  tries=$((tries+1))
  sleep 1
 done
}
pid_for init
[ "$found" = 1 ] || fail pid1
wait_listener
inetpid=$found
pid_for syslogd
logpid=$found
grep -q 'starting pid' /run/messages || fail bootlog
logger -t labcheck -p auth.notice LOCAL_1
sleep 1
grep -q 'auth.notice labcheck: LOCAL_1' /run/messages || fail notice
echo 'interface absent123' >/run/lab-dhcp.conf
echo 'pidfile /run/lab-dhcp.pid' >>/run/lab-dhcp.conf
timeout 5 udhcpd -f -S /run/lab-dhcp.conf >/dev/null 2>&1 || :
sleep 1
grep -q 'udhcpd.*started' /run/messages || fail dhcp
echo "SVC logs OK"
sample log0 "$logpid"
i=0
while [ "$i" -lt 210 ];do
 echo "SAMPLE$i abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz abcdefghijklmnopqrstuvwxyz"
 i=$((i+1))
done | logger -t rotation
sleep 1
sample log1 "$logpid"
grep -q 'rotation: SAMPLE209 ' /run/messages || fail logtail
grep -q 'rotation: SAMPLE0 ' /run/messages.0 || fail loghead
[ "$(stat -c %a /run/messages)" = 600 ] && [ "$(stat -c %a /run/messages.0)" = 600 ] || fail logmode
count=0
for f in /run/messages.0 /run/messages;do
 while read -r line; do
  case "$line" in *'rotation: SAMPLE'*) case "$line" in *"rotation: SAMPLE$count "*) count=$((count+1));; *) fail sequence;; esac;; esac
 done <"$f"
done
[ "$count" = 210 ] || fail count
echo "SVC rotated $count"
listener || fail listener
sample net0 "$inetpid"
for k in 1 2 3 4;do banner || fail "ssh-$k"; done
sleep 1
sample net1 "$inetpid"
echo "SVC ssh OK"
pid_for mdnsd
old=$found
sample init0 1
kill -KILL "$old" || fail signal
sleep 4
sample init1 1
pid_for mdnsd
[ "$found" != "$old" ] && [ ! -d "/proc/$old" ] || fail respawn
echo "SVC respawn OK"
wait_listener
[ "$found" = "$inetpid" ] || fail listener-changed
kill -TERM "$inetpid" || fail term
wait_listener "$inetpid"
[ ! -d "/proc/$inetpid" ] || fail not-reaped
inetpid=$found
/etc/init.d/S85ssh stop >/dev/null 2>&1 || fail stop
sleep 4
[ ! -e /run/.es-inetd-request ] && [ -f /run/.es-inetd-stopped ] || fail stop-state
if listener || find_pid inetd || [ -d "/proc/$inetpid" ]; then fail stopped; fi
/etc/init.d/S85ssh start >/dev/null 2>&1 || fail start
wait_listener "$inetpid"
banner || fail banner
echo SVC_COMPLETE
