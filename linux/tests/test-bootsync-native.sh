#!/bin/sh
# The native daemon needs a host C compiler, no cross-toolchain or board.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../buildroot-external/package/bootsyncd/src
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# Exercise the actual bFLT small-program stack list before a cross build.
mkdir -p "$work/target/usr/lib/board"
touch "$work/target/usr/lib/board/c6-recover"
touch "$work/target/usr/lib/board/bootsyncd" "$work/target/usr/lib/board/link-txpower"
sed -n '/for bin in usr\/lib\/board\/bootsyncd /,/^[[:space:]]*done$/p' \
	"$here/../m3-lab/post-build.sh" > "$work/stacks"
(
	TARGET_DIR=$work/target
	FLTHDR=record_stack
	record_stack() { printf '%s %s %s\n' "$1" "$2" "$3"; }
	. "$work/stacks"
) > "$work/applied"
grep -Fx -- "-s 16384 $work/target/usr/lib/board/bootsyncd" "$work/applied"
grep -Fx -- "-s 16384 $work/target/usr/lib/board/link-txpower" "$work/applied"
grep -Fx -- "-s 16384 $work/target/usr/lib/board/c6-recover" "$work/applied"
cd "$work"
flags="-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Os"
cc=${CC:-cc}
"$cc" $flags "$src/bootsyncd.c" "$src/network.c" -o daemon
"$cc" $flags '-DROOT=".bootsync-network-test"' "$here/test-bootsync-network.c" "$src/network.c" -o network
"$cc" $flags "$here/test-bootsync-drive.c" -o drive
"$cc" $flags -I"$src" "$here/test-bootsync-io.c" -o io-test
"$cc" $flags -I"$src" "$here/test-bootsync-idle.c" -o idle-test
"$cc" $flags "$src/c6-recover.c" "$src/c6-rebind.c" "$src/net/gpio.c" -o c6-recover
"$cc" $flags -I"$src" "$here/test-c6-rebind.c" -o rebind-test
./rebind-test
"$cc" $flags -I"$src" "$here/test-c6-resume.c" -o resume-test
./resume-test
mkdir -p board/run board/tmp board/usr/sbin board/sys/class/udc \
	board/sys/module/usb_f_mass_storage/parameters udc-device/udc/u/gadget/lun0
mkdir -p idle/run idle/tmp idle/proc idle/sys/class/net/wlan0 \
	idle/sys/module/usb_f_mass_storage/parameters \
	idle/sys/firmware/devicetree/base/soc/usb@50000000 \
	idle/sys/firmware/devicetree/base/soc/usb@50040000
"$cc" $flags "$src/txpower.c" -o txpower
"$cc" $flags "$here/test-link-txpower.c" -o link-test
./link-test
./io-test
./network
./idle-test
./drive > drive.log
cat drive.log
grep -q "S40network pid .* exited with status 23" drive.log
