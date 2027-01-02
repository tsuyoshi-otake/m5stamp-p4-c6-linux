#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host-only: exercise the shell as a process and via a controlling PTY.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
tests=$linux/tests/m5sh
src=$linux/buildroot-external/package/respawn/src/m5sh
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
CC=${HOSTCC:-${CC:-cc}}
export CC
python=${PYTHON:-python3}
set -- -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Os -fno-builtin -I"$src"
if [ "${SANITIZE:-0}" = 1 ]; then
	set -- "$@" -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie -g
fi
for mode in 0 1 2; do
	"$CC" "$@" -DSH_P4_BITS="$mode" "$tests/test-fast.c" -o "$tmp/fast"
	"$tmp/fast"
	"$CC" "$@" -DSH_P4_BITS="$mode" "$tests/test-parse.c" "$src/parse.c" -o "$tmp/parse"
	"$tmp/parse"
done
sh "$tests/test-fast.sh" "$src"

# Only the fault-injection binary gets linker wrappers. The host fork path
# exercises the parent's cleanup; the RV32 vfork trampoline needs a guest.
cat > "$tmp/fault.c" <<'C'
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
extern int __real_execve(const char *, char *const *, char *const *);
extern pid_t __real_fork(void);
extern int __real_pipe2(int *, int);

static int fail(const char *s)
{
	const char *mode = getenv("M5SH_TEST_FAIL");
	return mode && !strcmp(s, mode);
}

int __wrap_execve(const char *file, char *const *args, char *const *env)
{
	if (fail("exec") && !strcmp(file, "/bin/true")) {
		errno = ENOMEM;
		return -1;
	}
	return __real_execve(file, args, env);
}

pid_t __wrap_fork(void)
{
	static unsigned calls;
	if (fail("fork") && ++calls == 2) {
		errno = ENOMEM;
		return -1;
	}
	return __real_fork();
}

int __wrap_pipe2(int *fds, int flags)
{
	static unsigned calls;
	if (fail("pipe") && ++calls == 2) {
		errno = EMFILE;
		return -1;
	}
	return __real_pipe2(fds, flags);
}
C
set -- "$@" "$src/main.c" "$src/process.c" "$src/parse.c" "$src/builtins.c" "$src/edit.c"
"$CC" "$@" "$tmp/fault.c" -Wl,--wrap=execve,--wrap=fork,--wrap=pipe2 -o "$tmp/fault"
for mode in 0 2; do
	"$CC" "$@" -DSH_P4_BITS="$mode" -o "$tmp/m5sh"
	"$python" "$tests/test-edit.py" "$tmp/m5sh"
	"$python" "$tests/test-exec.py" "$tmp/m5sh" "$tmp/fault"
done
