#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Test-only. Run in a disposable P4 guest, never on a live board.
[ -e /sys/kernel/board/nommu_pool ] && [ -x /c-hook ] || exit 1
exec >/dev/ttyGS1 2>&1
sleep 2
fail() { echo "DTEST FAIL $1"; echo DTEST_DONE; exit 1; }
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
server() {
 mask=$1
 ifconfig lo 127.0.0.1 netmask "$mask" up || fail lo
 sed -e 's/192\.168\.4\./127.0.0./g' -e 's/^interface wlan0/interface lo/' -e "s/^opt subnet .*/opt subnet $mask/" /etc/udhcpd.conf >/run/test-server
 : >/run/udhcpd.leases
 /usr/sbin/udhcpd -f /run/test-server >/run/s-out 2>&1 &
 s=$!
 sleep 2
 snap "ready$2" "$s"
 sleep 5
 snap "idle$2" "$s"
 if [ -x /peer ]; then
  timeout 20 /peer "$2" || fail "peer$2"
  echo "DTEST peer$2 rc=0"
  grep -E "^udhcpd: (cannot|invalid)" /run/s-out || :
  sleep 1
  snap "served$2" "$s"
 fi
 kill "$s"
 wait "$s"
 echo "DTEST server_end $2"
}
if [ -f /offer ];then client;fi
if [ -f /peer ];then
 server 255.255.255.0 24
 server 255.255.255.224 27
fi
if [ -x /lease-probe ];then
 for trial in 1 2 3; do
  for mode in time mem; do
   echo 'nameserver 127.0.0.3 # keep' >/etc/resolv.conf
   rm -f /run/status.txt /run/.last_status
   /lease-probe "$mode" || fail "hook-$trial-$mode"
   grep -q '^status=CONNECTED$' /run/status.txt || fail connected
   grep -q '^ip_address=127.0.0.1$' /run/status.txt || fail ip
   grep -q '^nameserver 127.0.0.2 # lo$' /etc/resolv.conf || fail resolver
   grep -q '^nameserver 127.0.0.3 # keep$' /etc/resolv.conf || fail keep
  done
 done
 if [ -x /usr/lib/board/lease-apply ];then
  interface=lo /usr/lib/board/lease-apply deconfig || fail deconfig
  grep -q '^status=DISCONNECTED$' /run/status.txt || fail disconnected
  if grep -q '# lo$' /etc/resolv.conf;then fail dns;fi
 fi
 echo 'DTEST hook OK'
fi
echo DTEST_DONE
