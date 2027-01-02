#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
[ -e /disposable ] || exit 1
trap 'echo NET_DONE' EXIT
fail() { echo "DTEST FAIL $1"; exit 1; }
ifconfig lo 127.0.0.1 up || fail lo
for trial in 1 2 3 4 5; do
 for mode in time mem; do
  for version in old new; do
   echo 'nameserver 127.0.0.3 # keep' > /etc/resolv.conf || fail init
   rm -f /run/status.txt /run/.last_status
   /lease-probe "$mode" "$version" || fail probe
   grep -q '^status=CONNECTED$' /run/status.txt || fail connected
   grep -q '^ip_address=127.0.0.1$' /run/status.txt || fail ip
   grep -q '^nameserver 127.0.0.2 # lo$' /etc/resolv.conf || fail resolver
   grep -q '^nameserver 127.0.0.3 # keep$' /etc/resolv.conf || fail keep
  done
 done
done
echo 'DTEST hook OK'

snap() {
 read -r pid name state rest <"/proc/$2/stat" || fail "missing-$1"
 set -- "$1" "$pid" "$name" $rest
 label=$1 pid=$2 name=$3
 shift 22
 size=$1
 while read -r key colon val; do
  case "$key" in
   se.sum_exec_runtime) ms=$val;;
   nr_switches) echo "DTEST $label $name $pid $size $ms $val"; return;;
  esac
 done <"/proc/$pid/sched"
 fail "sched-$label"
}
client() {
 /offer &
 peer=$!
 sleep 1
 [ -f /run/offer-ready ] || { wait "$peer"; fail "peer-$?"; }
 /sbin/udhcpc -f -i lo -s /c-hook -t 3 -T 1 -A 1 >/run/c-out 2>&1 &
 c=$!
 sleep 4
 if ! grep -q '^bound$' /run/c-events; then
  grep -e '^udhcpc:' /run/c-out|head -4
  grep -E '^(deconfig|invalid|leasefail)$' /run/c-events|head -4
  kill "$c" "$peer"; fail bind
 fi
 snap bound "$c"
 sleep 5
 snap cidle "$c"
 kill -USR1 "$c"
 sleep 3
 grep -q '^renew$' /run/c-events || fail renew
 snap renew "$c"
 kill -USR2 "$c"
 sleep 2
 if [ "$(grep -c '^deconfig$' /run/c-events)" -lt 2 ]; then fail release;fi
 snap release "$c"
 kill -USR1 "$c"
 sleep 4
 if [ "$(grep -c '^bound$' /run/c-events)" -lt 2 ];then fail reacquire;fi
 kill "$c" "$peer"
 wait "$c"
 wait "$peer"
 echo 'DTEST client_end'
}
client
echo NET_OK
