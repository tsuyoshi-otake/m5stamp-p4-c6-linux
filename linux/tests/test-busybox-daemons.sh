#!/bin/sh
# A reused Buildroot target may contain single-applet or combined binaries.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
TARGET_DIR=$tmp/root
post=linux/m3-lab/post-build.sh
pkg=linux/buildroot-external/package/lab-services
sed -n '/^link_lab_services() {$/,/^}$/p' "$post" > "$tmp/link"
# shellcheck source=/dev/null
. "$tmp/link"
mkdir -p "$TARGET_DIR/bin" "$TARGET_DIR/sbin" "$TARGET_DIR/usr/sbin" "$TARGET_DIR/usr/lib/board"
hook=$TARGET_DIR/usr/lib/board/lease-apply
printf 'bFLT' > "$hook"
chmod +x "$hook"
touch "$TARGET_DIR/bin/busybox-daemons" "$TARGET_DIR/bin/busybox"
chmod +x "$TARGET_DIR/bin/busybox"
ln -s bin/busybox "$TARGET_DIR/linuxrc"
links='sbin/init usr/sbin/inetd sbin/syslogd sbin/udhcpc usr/sbin/udhcpd'
for path in $links; do
	name=${path##*/}
	test -f "$pkg/src/$name.c"
	touch "$TARGET_DIR/bin/busybox-$name"
	printf 'bFLT' > "$TARGET_DIR/usr/lib/board/$name"
	chmod +x "$TARGET_DIR/usr/lib/board/$name"
	ln -s /bin/busybox-daemons "$TARGET_DIR/$path"
done
link_lab_services
link_lab_services
for path in $links; do
	name=${path##*/}
	real=$TARGET_DIR/usr/lib/board/$name
	test -L "$TARGET_DIR/$path"
	test "$(readlink -f "$TARGET_DIR/$path")" = "$real"
	test ! -e "$TARGET_DIR/bin/busybox-$name"
	# Missing, symlink, non-native format, and non-executable must all fail.
	mv "$real" "$tmp/saved"
	if (link_lab_services) 2>/dev/null; then exit 1; fi
	ln -s "$tmp/saved" "$real"
	if (link_lab_services) 2>/dev/null; then exit 1; fi
	rm "$real"
	printf '#!/bin/sh\n' > "$real"
	chmod +x "$real"
	if (link_lab_services) 2>/dev/null; then exit 1; fi
	mv "$tmp/saved" "$real"
	chmod -x "$real"
	if (link_lab_services) 2>/dev/null; then exit 1; fi
	chmod +x "$real"
done
test ! -L "$TARGET_DIR/linuxrc"
test ! -e "$TARGET_DIR/bin/busybox-daemons"
test -x "$TARGET_DIR/bin/busybox"
# Exercise the very same stack assignment used by the finalizer.
sed -n '/for bin in usr\/lib\/board\/bootsyncd /,/^[[:space:]]*done$/p' "$post" > "$tmp/stacks"
FLTHDR=record_stack
record_stack() { printf '%s %s %s\n' "$1" "$2" "$3"; }
# shellcheck source=/dev/null
. "$tmp/stacks" > "$tmp/log"
for path in $links; do
	grep -Fxq -- "-s 16384 $TARGET_DIR/usr/lib/board/${path##*/}" "$tmp/log"
done
grep -Fxq -- "-s 16384 $hook" "$tmp/log"
rm "$hook"
if (link_lab_services) 2>/dev/null; then exit 1; fi
