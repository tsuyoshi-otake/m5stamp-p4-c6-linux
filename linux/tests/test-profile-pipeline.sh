#!/bin/sh
# Simulate sysfs and procfs without changing the host counters.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed 's|/proc/|./proc/|g; s|/sys/|./sys/|g; s|/tmp/|./tmp/|g' \
	linux/tools/profile-pipeline.sh > "$tmp/profile"
cd "$tmp"
mkdir -p tmp proc/net sys/kernel/board sys/class/block/mtdblock0
echo '10.00 1.00' > proc/uptime
printf 'allocstall_normal 0\nallocstall_dma 2\n' > proc/vmstat
for file in proc/meminfo proc/interrupts proc/softirqs proc/net/dev sys/kernel/board/nommu_pool; do
	: > "$file"
done
statfile=sys/class/block/mtdblock0/stat
echo 'exit 0' > pipe
must_fail() {
	if sh profile pipe 1 idle io > out 2> err; then exit 1; fi
	grep -q 'cannot measure' err
	! grep -q '^PASS' out
}
must_fail
sh profile pipe 1 idle > out
grep -qx 'PASS 1' out
grep -qx 'allocstall_dma 2' out
echo '1 2 broken 4' > "$statfile"
must_fail
echo '1 2 3' > "$statfile"
must_fail
echo '1 2 3 4 5' > "$statfile"
echo "echo '1 2 9 12 0' > $statfile" > pipe
sh profile pipe 2 idle io > out
grep -qx 'flash 1 6 8' out
grep -qx 'flash 2 0 0' out
grep -qx 'PASS 2' out
echo "echo '1 2 1 1 0' > $statfile" > pipe
must_fail
echo "rm -f $statfile" > pipe
must_fail
echo 'PASS: pipeline flash counter checks'
