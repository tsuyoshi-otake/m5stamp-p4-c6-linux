#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise all three entry points without touching a board or mounting FAT.
set -eu
unset CDPATH PYTHONOPTIMIZE
tab5=0
linux=$(cd "$(dirname "$0")/.." && pwd)
src=$linux/buildroot-external/package/lab-services/src/m5-config
tests=$linux/tests
reference=$linux/m3-lab/rootfs-overlay/usr/bin/m5-config
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
trap 'exit 130' HUP INT TERM
cli=$build/m5-config
menu=$build/m5-config-menu
writer=$build/m5-config-write

compile() {
	binary=$1
	shift
	"${HOSTCC:-cc}" -D_GNU_SOURCE -DM5_TAB5="$tab5" -std=gnu11 -Os \
		-Wall -Wextra -Werror -ffunction-sections -fdata-sections \
		-Wl,--gc-sections -o "$binary" "$src/config.c" "$@"
}
compile "$cli" "$src/cli.c"
compile "$writer" "$src/write.c" "$src/write-edit.c"
compile "$menu" "$src/menu.c" "$src/menu-ble.c" "$src/menu-board.c" \
	"$src/menu-devices.c" "$src/ui.c" "$src/ui-text.c" "$src/ui-palette.c"

python3 "$tests/m5-config/test-cli.py" "$cli" "$tab5" "$reference" "$menu" "$writer"
python3 "$tests/m5-config/test-ui.py" "$menu"
python3 "$tests/m5-config/test-menu.py" "$menu"
python3 "$tests/m5-config/test-write.py" "$writer"

# Reuse the exact expected output from the shell implementation's batch
# fixture. Only the command invocation changes. No edits to tracked files.
export M5CFG_NATIVE_CLI="$cli" M5CFG_MENU="$menu" M5CFG_WRITER="$writer"
sed 's/sh "\$tool"/"$M5CFG_NATIVE_CLI"/g' "$tests/test-config-batch.sh" > "$build/batch.sh"
grep -q '"\$M5CFG_NATIVE_CLI" get' "$build/batch.sh"
sh "$build/batch.sh"

# Run legacy scenarios 1–14 (CLI and tar-backed save). Skip the separate
# Tab5 preamble that rewrites a shell script, and stop before the touch menu.
# Require the boundary markers and check the fixture's accumulated failures.
legacy=$tests/test-m3-lab-m5-config.sh
grep -q '^# 15\. touch layer' "$legacy"
sed -e '/^# 15\. touch layer/,$d' \
	-e '/^# Native C6 actions /,/^rm -f "\$tmp\/etc-board\/default-hostname"/d' \
	-e 's/^repo_root=.*/repo_root=$M5CFG_TEST_ROOT/' \
	-e 's/sh "\$tool"/"$M5CFG_NATIVE_CLI"/g' "$legacy" > "$build/drive.sh"
grep -q '^# 14\. leftover state' "$build/drive.sh"
grep -q '"\$M5CFG_NATIVE_CLI" set' "$build/drive.sh"
printf '%s\n' '[ "$fails" -eq 0 ]' >> "$build/drive.sh"
M5CFG_TEST_ROOT="$linux/.." TMPDIR="$build" sh "$build/drive.sh"
echo "PASS: native m5-config CLI, batch, menu and writer (M5_TAB5=$tab5)"

# Local-only recovery must agree with the network service on tty device names.
cat > "$build/device.c" <<'C'
#include <string.h>
#include "console.h"
int main(void)
{
	return !cfg_console_device("/dev/console") || !cfg_console_device("/dev/ttyGS1") ||
	       !cfg_console_device("/dev/tty1") || cfg_console_device("/dev/tty") ||
	       cfg_console_device("/dev/pts/1") || cfg_console_device("/dev/ttyGS") ||
	       cfg_console_device("/dev/tty1extra") || cfg_console_device("pipe:[111]");
}
C
"${HOSTCC:-cc}" -Wall -Wextra -Werror -I"$src" "$build/device.c" -o "$build/device"
"$build/device"

# Repeat the overlay step in a disposable tree, including an incremental run.
TARGET_DIR=$build/root
mkdir -p "$TARGET_DIR/usr/bin" "$TARGET_DIR/usr/lib/board"
cp "$reference" "$TARGET_DIR/usr/bin/m5-config"
for bin in cli write menu; do
	cp "$cli" "$TARGET_DIR/usr/lib/board/m5-config-$bin"
done
sed -n '/^# Install the native CLI after the overlay/,/^ln -sf .*m5-config-cli /p' \
	"$linux/m3-lab/post-build.sh" > "$build/install"
for pass in 1 2; do
	# shellcheck source=/dev/null
	. "$build/install"
	cmp "$TARGET_DIR/usr/bin/m5-config" "$cli"
	cmp "$TARGET_DIR/usr/lib/board/m5-config-legacy" "$reference"
done
