#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise both build modes, with no access to a real /run or login shell.
set -eu
pkg=$(cd "$(dirname "$0")/../buildroot-external/package" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/selection.c" <<'C'
#include <sys/syscall.h>
#include <assert.h>
#include "watch-io.h"

static int override, marker, executable;
static long probe(long n, ...)
{
	assert(n == SYS_faccessat);
	va_list ap;
	va_start(ap, n);
	assert(va_arg(ap, int) == AT_FDCWD);
	const char *file = va_arg(ap, const char *);
	int mode = va_arg(ap, int);
	va_end(ap);
	if (!strcmp(file, "/usr/bin/m5sh")) {
		assert(mode == X_OK);
		return executable ? 0 : -1;
	}
	assert(mode == F_OK);
	if (!strcmp(file, "/run/m5sh")) return marker ? 0 : -1;
	assert(!strcmp(file, "/run/m5sh-hush"));
	errno = override == 2 ? EACCES : ENOENT;
	return override == 1 ? 0 : -1;
}
#define main test_only
#define syscall probe
#include "init.c"
#undef main
#undef syscall

int main(void)
{
	struct job j = {.tty = "/dev/ttyGS1", .command = "-/bin/sh"};
	for (override = 0; override <= 2; ++override)
		for (marker = 0; marker <= 1; ++marker)
			for (executable = 0; executable <= 1; ++executable) {
				j.action = ASKFIRST;
				assert(use_m5sh(&j) == (!override && executable && (marker || M5SH_DEFAULT)));
				j.action = RESPAWN;
				assert(!use_m5sh(&j));
				j.action = ONCE;
				assert(!use_m5sh(&j));
			}
	j.action = ASKFIRST;
	j.tty[0] = 0;
	assert(!use_m5sh(&j));
	return 0;
}
C
for enabled in 0 1; do
	"${CC:-cc}" -std=gnu11 -D_GNU_SOURCE -DM5SH_DEFAULT="$enabled" -Os -Wall -Wextra -Werror \
		-I"$pkg/bootsyncd/src" -I"$pkg/lab-services/src" "$tmp/selection.c" -o "$tmp/test"
	"$tmp/test"
done
echo 'PASS: local shell default, explicit markers and missing binary fallback'
