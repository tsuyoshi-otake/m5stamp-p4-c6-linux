#!/bin/sh
# Exercise image checks and LUN reads on ordinary files, without a mount.
set -eu
usr=$(cd "$(dirname "$0")/../m3-lab/rootfs-overlay/usr" && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
RUN_DIR=$d
BOOT_IMG="$d/boot image"
UDC_ROOT=$d/udc
_lib=$usr/lib/board
sed -n '/^boot_hash()/,/^}/p; /^file_changed()/,/^}/p' "$usr/sbin/bootsyncd" > "$d/lib"
sed -n '/^img_hash()/,/^}/p' "$usr/sbin/boot-edit" >> "$d/lib"
sed -n '/^read_backing_file()/,/^}/p' "$usr/sbin/usb-lun" >> "$d/lib"
. "$d/lib"

# Only exact equality skips application, including two empty files.
a="$d/staged file" b="$d/live file"
: > "$a"; : > "$b"
if file_changed "$a" "$b"; then exit 1; fi
printf 'a\000b\n' > "$a"
file_changed "$a" "$b"
printf 'a\000c\n' > "$b"
file_changed "$a" "$b"
cp "$a" "$b"
if file_changed "$a" "$b"; then exit 1; fi
file_changed "$a" "$d/missing"
file_changed "$d/missing" "$b"
file_changed "$d" "$d"
file_changed "" "$b"
( cmp() { return 2; }; file_changed "$a" "$b" )
( PATH="$d/empty"; file_changed "$a" "$b" )

# The image hash remains the same across the daemon and both editors.
cp "$a" "$BOOT_IMG"
expected=$(md5sum "$BOOT_IMG")
check_hash() {
	"$1" "$BOOT_IMG"
	test "$HASH" = "${expected%% *}"
	if "$1" "$d/missing"; then exit 1; fi
	test -z "$HASH"
}
check_hash boot_hash
check_hash img_hash
. "$_lib/m5-config-write.sh"
check_hash img_hash

# No UDC, incomplete UDC, ejected LUN, and host-owned LUN.
drive_available
LUN_FILE="$UDC_ROOT/u/device/udc/c/gadget/lun0/file"
mkdir -p "${LUN_FILE%/*}" "$d/bin"
if drive_available || read_backing_file; then exit 1; fi
: > "$LUN_FILE"
drive_available
read_backing_file
test -z "$BACKING"
echo "$BOOT_IMG" > "$LUN_FILE"
if drive_available; then exit 1; fi
read_backing_file
test "$BACKING" = "$BOOT_IMG"

# Refused applets do not turn into a valid hash or an ejected LUN.
printf '#!/bin/sh\necho partial\nexit "$DENIED"\n' > "$d/bin/md5sum"
printf '#!/bin/sh\nexit 1\n' > "$d/bin/head"
printf '#!/bin/sh\n[ -z "$PARTIAL" ] || echo "$PARTIAL"\nexit 1\n' > "$d/bin/cat"
chmod +x "$d/bin/"*
(
	PATH="$d/bin:$PATH"
	export DENIED PARTIAL
	for DENIED in 126 127 139; do
		rc=0
		img_hash "$BOOT_IMG" || rc=$?
		test "$rc" -eq 4 && test -z "$HASH" || exit 1
	done
	PARTIAL=
	if drive_available || read_backing_file; then exit 1; fi
	# Even correct-looking output followed by a failed read cannot detach.
	PARTIAL=$BOOT_IMG
	: > "$RUN_DIR/.bootsync-ready"
	echo 'not attached' > "$UDC_ROOT/u/state"
	_nap() { : > "$RUN_DIR/.boot-reserve/error"; }
	if reserve_drive 2>/dev/null; then exit 1; fi
)
test "$(cat "$LUN_FILE")" = "$BOOT_IMG"
echo 'PASS: drive comparisons, image hashes and LUN read failures'
