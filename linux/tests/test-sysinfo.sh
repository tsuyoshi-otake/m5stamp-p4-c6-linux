#!/bin/sh
# Compare the reference shell script and host-built native status report.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
src=$linux/buildroot-external/package/lab-services/src/sysinfo
root=$(mktemp -d)
trap 'chmod u+rwx "$root/etc" "$root/run" "$root/sys/kernel/board" 2>/dev/null || :; rm -rf "$root"' EXIT
export root
mkdir -p "$root/bin" "$root/etc" "$root/proc" "$root/run" "$root/sys/fs/pstore" \
	"$root/sys/class/net/wlan0" "$root/sys/kernel/board"
sed -e 's|/usr/sbin/usb-lun|usb-lun|g' \
	-e 's|/etc/|"$root"/etc/|g; s|/proc/|"$root"/proc/|g' \
	-e 's|/sys/|"$root"/sys/|g; s|/run/|"$root"/run/|g' \
	"$linux/m3-lab/rootfs-overlay/usr/sbin/sysinfo" > "$root/sysinfo"
"${HOSTCC:-cc}" -D_GNU_SOURCE -std=gnu11 -fno-builtin -Wall -Wextra -Werror -Os \
	-DROOT="\"$root\"" -I"$src" "$src/main.c" "$src/io.c" \
	"$linux/tests/sysinfo/fixture.c" -Wl,--wrap=call6 -o "$root/native"

# Count external commands, including filters in pipelines with discarded output.
host_path=$PATH
export host_path
cat > "$root/bin/stub" <<'SH'
#!/bin/sh
name=${0##*/}
echo "$name" >> "$root/calls"
PATH=$host_path
case "$name" in
	uname) [ ! -e "$root/uname-off" ] && echo 'Linux board 7.2.11 test riscv32 GNU/Linux' ;;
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

	: > "$root/calls"
	PATH="$root/bin" "$root/native" > "$root/native-out" 2> "$root/native-err"
	diff -u /dev/null "$root/calls"
	diff -u /dev/null "$root/native-err"
	diff -u "$root/out" "$root/native-out"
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
kernel: Linux board 7.2.11 test riscv32 GNU/Linux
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

# Exercise open errors without requiring privileges. Root can bypass mode bits.
if [ "$(id -u)" -ne 0 ]; then
	chmod 000 "$root/etc" "$root/run" "$root/sys/kernel/board"
	run uname ifconfig grep iw head usb-lun dmesg tail ls
	grep -qx unknown "$root/out"
	grep -qx 'nommu_pool: not available' "$root/out"
	grep -qx 'wake_info: not available' "$root/out"
	grep -Fqx '== usb lun ==' "$root/out"
	chmod 700 "$root/etc" "$root/run" "$root/sys/kernel/board"
fi

# Cross two scratch-buffer boundaries in one line. Preserve whitespace,
# literal backslashes and a missing newline even beside the next heading.
printf '%s' 'version=2' > "$root/etc/build-info"
printf '%s' '2.3 1.3' > "$root/proc/uptime"
printf '%s\n%s' 'SwapFree: 123 kB' 'MemFree: 4 kB' > "$root/proc/meminfo"
{
	printf ' \t%s  \n' 'ssid=  A\B'
	awk 'BEGIN { for (i=0;i<17000;i++) printf "x" }'
	printf '%s' '  \z  '
} > "$root/run/status.txt"
run uname ifconfig grep iw head usb-lun dmesg tail ls
grep -Fqx 'version=2kernel: Linux board 7.2.11 test riscv32 GNU/Linux' "$root/out"
grep -Fqx '2.3 1.30.1 0.2 0.3' "$root/out"
grep -Fqx 'MemFree: 4 kB' "$root/out"
grep -Fq '  \z  == usb lun ==' "$root/out"

rm -f "$root/etc/build-info" "$root/sys/kernel/board/"* "$root/sys/fs/pstore/"*
rm -f "$root/proc/"* "$root/run/status.txt"
touch "$root/uname-off"
run uname ifconfig grep iw head usb-lun dmesg tail
grep -qx unknown "$root/out"
grep -Fqx 'kernel: ' "$root/out"
grep -qx 'nommu_pool: not available' "$root/out"
grep -qx 'wake_info: not available' "$root/out"
grep -q '^no pstore record' "$root/out"
echo 'PASS: sysinfo shell/native output, legacy command counts and zero native helper calls'

if [ -c /dev/full ] && "$root/native" > /dev/full; then
	echo 'sysinfo silently accepted a failed write' >&2
	exit 1
fi
# Compile all production modules together without probing the host's network.
"${HOSTCC:-cc}" -D_GNU_SOURCE -std=gnu11 -fno-builtin -Wall -Wextra -Werror -Os \
	"$src"/*.c -o "$root/full"
unset PYTHONOPTIMIZE
tests=$linux/tests/sysinfo
for t in crash log wifi; do
	python3 "$tests/test-$t.py" "$src"
done
python3 "$tests/test-usb.py" "$src" "$linux/m3-lab/rootfs-overlay/usr/sbin/usb-lun"

# Exercise the actual post-build replacement in a disposable root.
TARGET_DIR=$root/target
mkdir -p "$TARGET_DIR/usr/lib/board" "$TARGET_DIR/usr/sbin"
cp "$linux/m3-lab/rootfs-overlay/usr/sbin/sysinfo" "$TARGET_DIR/usr/sbin/"
sed -n '/^test -x .*board\/sysinfo"/,/^ln -sf .*sbin\/sysinfo"/p' \
	"$linux/m3-lab/post-build.sh" > "$root/install"
export TARGET_DIR
if sh -e "$root/install"; then
	echo 'post-build accepted a missing sysinfo' >&2
	exit 1
fi
cp "$root/full" "$TARGET_DIR/usr/lib/board/sysinfo"
sh -e "$root/install"
test "$(readlink "$TARGET_DIR/usr/sbin/sysinfo")" = ../lib/board/sysinfo
test -x "$TARGET_DIR/usr/sbin/sysinfo"
echo 'PASS: sysinfo installation and missing executable check'
