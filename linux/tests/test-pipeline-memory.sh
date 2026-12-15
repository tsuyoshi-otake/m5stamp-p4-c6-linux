#!/bin/sh
# Exercise the boot function in a private tree, without touching host sysctls.
set -eu
s05=linux/m3-lab/rootfs-overlay/etc/init.d/S05tmpfs
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
grep -qx '[[:space:]]*tune_exec_memory' "$s05"
sed -n '/^tune_exec_memory() {$/,/^}$/p' "$s05" |
	sed 's|/proc/|./proc/|g; s|/sys/class/|./sys/class/|g; s|/etc/|./etc/|g' > "$tmp/tune"
cd "$tmp"
. ./tune
mkdir -p etc/board proc/self proc/sys/vm sys/class/bdi/31:0 sys/class/bdi/179:0
ra=sys/class/bdi/31:0/read_ahead_kb
sd=sys/class/bdi/179:0/read_ahead_kb
vm=proc/sys/vm/min_free_kbytes
bg=proc/sys/vm/dirty_background_ratio
limit=proc/sys/vm/dirty_ratio
echo 128 > "$sd"
check() {
	echo 128 > "$ra"
	echo 4096 > "$vm"
	echo 10 > "$bg"
	echo 20 > "$limit"
	tune_exec_memory
	test "$(cat "$vm")" = "$1"
	test "$(cat "$ra")" = "$2"
	test "$(cat "$sd")" = 128
}

echo '1 0 31:0 / / ro,relatime - squashfs /dev/root ro' > proc/self/mountinfo
check 1024 128  # Stamp-P4
test "$(cat "$bg")" = 10
test "$(cat "$limit")" = 20
touch etc/board/default-hostname
check 768 0     # Tab5
test "$(cat "$bg")" = 5
test "$(cat "$limit")" = 10
echo '2 1 31:0 / /mnt ro - squashfs /dev/mtdblock0 ro' > proc/self/mountinfo
echo '1 0 179:0 / / ro - squashfs /dev/root ro' >> proc/self/mountinfo
check 768 128
echo '1 0 31:0 / / ro - ext2 /dev/root ro' > proc/self/mountinfo
check 768 128
rm proc/self/mountinfo
check 768 128
echo '1 0 31:0 / / ro - squashfs /dev/root ro' > proc/self/mountinfo
rm "$ra"
rmdir sys/class/bdi/31:0
echo 4096 > "$vm"
tune_exec_memory
test "$(cat "$vm")" = 768
rm "$vm" "$bg" "$limit"
rmdir proc/sys/vm
tune_exec_memory
echo 'PASS: pipeline memory settings'
