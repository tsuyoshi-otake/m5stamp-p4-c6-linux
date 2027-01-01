#!/bin/sh
# Test the installed script against a small, synthetic procfs and sysfs.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
export root
mkdir -p "$root/bin" "$root/etc" "$root/proc" "$root/run" "$root/sys/fs/pstore" \
	"$root/sys/class/net/wlan0" "$root/sys/kernel/board"
sed -e 's|/usr/sbin/usb-lun|usb-lun|g' \
	-e 's|/etc/|"$root"/etc/|g; s|/proc/|"$root"/proc/|g' \
	-e 's|/sys/|"$root"/sys/|g; s|/run/|"$root"/run/|g' \
	"$linux/m3-lab/rootfs-overlay/usr/sbin/sysinfo" > "$root/sysinfo"

# Count external commands, including filters in pipelines with discarded output.
host_path=$PATH
export host_path
cat > "$root/bin/stub" <<'SH'
#!/bin/sh
name=${0##*/}
echo "$name" >> "$root/calls"
PATH=$host_path
case "$name" in
	uname) echo 'Linux board' ;;
	ifconfig) printf '%s\n' 'wlan0 HWaddr aa:bb' '  inet addr:192.0.2.1' '  dropped:0' ;;
	iw) printf '%s\n' Connected '  SSID: demo' '  freq: 2412' '  RX: 1000' ;;
	usb-lun) echo device-owned ;;
	dmesg) echo booted ;;
	ls) [ "$1" = -l ] && echo dmesg-ramoops-0 ;;
	*) exec "$name" "$@" ;;
esac
SH
chmod +x "$root/bin/stub"
for cmd in cat grep head uname ifconfig iw usb-lun dmesg tail ls; do
	ln -s stub "$root/bin/$cmd"
done
run() {
	: > "$root/calls"
	PATH="$root/bin:$host_path" sh "$root/sysinfo" > "$root/out"
	printf '%s\n' "$@" | sort > "$root/expected-calls"
	sort "$root/calls" > "$root/actual-calls"
	diff -u "$root/expected-calls" "$root/actual-calls"
}

printf '%s\n' 'version=1' '-n' > "$root/etc/build-info"
echo '10.0 4.0' > "$root/proc/uptime"
echo '0.1 0.2 0.3' > "$root/proc/loadavg"
printf '%s\n' 'MemTotal:  100 kB' 'MemFree:  20 kB' 'SwapFree:  2 kB' \
	'MemAvailable:  30 kB' > "$root/proc/meminfo"
echo 'used 200' > "$root/sys/kernel/board/nommu_pool"
echo 'timer' > "$root/sys/kernel/board/wake_info"
printf '%s' 'ssid=  A\B' > "$root/run/status.txt"
touch "$root/sys/fs/pstore/dmesg-ramoops-0"
cat > "$root/expected" <<'OUT'
== release ==
version=1
-n
kernel: Linux board
== uptime / load ==
10.0 4.0
0.1 0.2 0.3
== memory (kB) ==
MemTotal:  100 kB
MemFree:  20 kB
MemAvailable:  30 kB
== nommu pool (bytes) ==
used 200
== wake (deep sleep) ==
timer
== wi-fi ==
wlan0 HWaddr aa:bb
  inet addr:192.0.2.1
Connected
  SSID: demo
  freq: 2412
ssid=  A\B== usb lun ==
device-owned
== recent kernel log ==
booted
== last crash ==
dmesg-ramoops-0
OUT

run uname ifconfig grep iw head usb-lun dmesg tail ls
diff -u "$root/expected" "$root/out"
rmdir "$root/sys/class/net/wlan0"
run uname usb-lun dmesg tail ls
grep -qx 'wlan0: not present' "$root/out"
grep -Fqx 'ssid=  A\B== usb lun ==' "$root/out"

# A missing sysfs network class is inconclusive. Keep the live probes.
rmdir "$root/sys/class/net"
run uname ifconfig grep iw head usb-lun dmesg tail ls
diff -u "$root/expected" "$root/out"

rm -f "$root/etc/build-info" "$root/sys/kernel/board/"* "$root/sys/fs/pstore/"*
run uname ifconfig grep iw head usb-lun dmesg tail
grep -qx unknown "$root/out"
grep -qx 'nommu_pool: not available' "$root/out"
grep -qx 'wake_info: not available' "$root/out"
grep -q '^no pstore record' "$root/out"
echo 'PASS: sysinfo output and command counts'
