#!/bin/sh
# Exercise the target finalizer without a Buildroot checkout or any devices.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
TARGET_DIR="$tmp/root"
pkg=linux/buildroot-external/package/busybox-daemons
sed -n '/^link_busybox_daemons() {$/,/^}$/p' linux/m3-lab/post-build.sh > "$tmp/link"
# shellcheck source=/dev/null
. "$tmp/link"

mkdir -p "$TARGET_DIR/bin" "$TARGET_DIR/sbin" "$TARGET_DIR/usr/sbin"
touch "$TARGET_DIR/bin/busybox-daemons" "$TARGET_DIR/bin/busybox"
chmod +x "$TARGET_DIR/bin/busybox-daemons" "$TARGET_DIR/bin/busybox"
ln -s bin/busybox "$TARGET_DIR/linuxrc"
links='sbin/init usr/sbin/inetd sbin/syslogd usr/sbin/udhcpd'
for path in $links; do
	name=${path##*/}
	touch "$TARGET_DIR/bin/busybox-$name"
	chmod +x "$TARGET_DIR/bin/busybox-$name"
	ln -s /bin/busybox-daemons "$TARGET_DIR/$path"
	# Single-applet builds skip the multi-call comm fix after re-exec.
	if [ "$name" != init ]; then
		grep -Fxq "CONFIG_BUSYBOX_EXEC_PATH=\"/$path\"" "$pkg/$name.config"
	fi
done
link_busybox_daemons
link_busybox_daemons
for path in $links; do
	test -L "$TARGET_DIR/$path"
	test "$(readlink -f "$TARGET_DIR/$path")" = "$TARGET_DIR/bin/busybox-${path##*/}"
done
test ! -L "$TARGET_DIR/linuxrc"
test ! -e "$TARGET_DIR/bin/busybox-daemons"
test -x "$TARGET_DIR/bin/busybox"

# A missing executable or an alias for the full BusyBox would invalidate
# the per-process memory bound. Both should fail the image build.
rm "$TARGET_DIR/bin/busybox-inetd"
if (link_busybox_daemons) 2>/dev/null; then exit 1; fi
ln -s busybox "$TARGET_DIR/bin/busybox-inetd"
if (link_busybox_daemons) 2>/dev/null; then exit 1; fi
