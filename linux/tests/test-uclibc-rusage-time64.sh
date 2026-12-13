#!/bin/sh
# uClibc-ng time64 struct rusage (GitHub issue #51): on riscv32 the kernel
# writes struct rusage with 32-bit timevals, 16 bytes shorter than the
# libc's 64-bit ones, and 1.0.57 handed it the caller's struct as it was.
# BusyBox `time` printed "user 2429042615h 10m 56s" for 2036 us.
#
# This test takes the two helpers out of the staged uClibc patch and runs
# them on the host against the riscv32 layouts: the libc struct with
# int64 tv_sec/tv_usec and 32-bit longs, and the kernel struct with 32-bit
# everything.  int64_t is 8-byte aligned in a struct on both riscv32 and
# x86-64, so the offsets are the board's.  It also checks that the old
# hand-over reproduces the number seen on the board.
set -u

repo_root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
patch="$repo_root/linux/m2/uclibc-patches/0001-time64-rusage-wait4-getrusage.patch"
build="$repo_root/linux/build-m1.sh"
tmp=${TMPDIR:-/tmp}/rusage64-test.$$
trap 'rm -rf -- "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp"

fails=0
ok() { echo "ok: $1"; }
bad() { echo "FAIL: $1"; fails=$((fails + 1)); }

[ -f "$patch" ] && ok "uClibc patch present" || { bad "no $patch"; exit 1; }
grep -q '"${script_dir}/m2/uclibc-patches/"\*.patch' "$build" &&
	grep -q '"${global_patch_stage}/uclibc/"' "$build" &&
	ok "build-m1.sh stages it for the uclibc package" ||
	bad "build-m1.sh does not stage m2/uclibc-patches into uclibc/"

# The two helpers as the patch leaves them in wait4.c: the new side of the
# hunk, i.e. its added and context lines.
sed -n '/^+static __always_inline char \*rusage_kernel_ptr/,/^+#endif/p' "$patch" |
	grep -v '^-' | sed 's/^.//; /^#endif/d' > "$tmp/helpers.h"
grep -q 'rusage_fixup_timevals' "$tmp/helpers.h" &&
	ok "helpers extracted from the patch" || bad "helpers not found in the patch"

cat > "$tmp/t.c" <<'EOF'
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>

#undef __always_inline
#define __always_inline inline
#undef __S32_TYPE
#define __S32_TYPE int32_t

/* uClibc-ng riscv32 with __UCLIBC_USE_TIME64__ */
struct timeval { int64_t tv_sec; int64_t tv_usec; };
struct rusage {
	struct timeval ru_utime, ru_stime;
	int32_t ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt,
		ru_nswap, ru_inblock, ru_oublock, ru_msgsnd, ru_msgrcv,
		ru_nsignals, ru_nvcsw, ru_nivcsw;
};
/* the kernel's struct rusage on riscv32 (__kernel_old_timeval, long 32) */
struct krusage { int32_t us, uu, ss, su; int32_t l[14]; };

#include "helpers.h"

static void kernel_write(char *p, const struct krusage *k)
{
	memcpy(p, k, sizeof(*k));
}

int main(void)
{
	struct krusage k = { 0, 2036, 1, 500000,
		{ 1234, 0, 0, 0, 77, 3, 0, 8, 9, 0, 0, 0, 11, 12 } };
	struct rusage ru;
	char *p;
	int bad = 0;

	/* 1.0.57: the caller's struct straight to waitid()/getrusage() */
	memset(&ru, 0x55, sizeof(ru));
	kernel_write((char *)&ru, &k);
	printf("old user %uh %um %02us\n",
		(unsigned)(ru.ru_utime.tv_sec / 3600),
		(unsigned)(ru.ru_utime.tv_sec % 3600) / 60,
		(unsigned)(ru.ru_utime.tv_sec % 60));

	/* patched */
	memset(&ru, 0x55, sizeof(ru));
	p = rusage_kernel_ptr(&ru);
	if (p - (char *)&ru != 16 || p - (char *)&ru + sizeof(k) != sizeof(ru)) {
		printf("bad window: offset %td, end %zu of %zu\n",
			p - (char *)&ru, p - (char *)&ru + sizeof(k), sizeof(ru));
		bad = 1;
	}
	kernel_write(p, &k);
	rusage_fixup_timevals(&ru, p);
	printf("new utime %lld.%06lld stime %lld.%06lld maxrss %d minflt %d"
		" majflt %d inblock %d oublock %d nvcsw %d nivcsw %d\n",
		(long long)ru.ru_utime.tv_sec, (long long)ru.ru_utime.tv_usec,
		(long long)ru.ru_stime.tv_sec, (long long)ru.ru_stime.tv_usec,
		ru.ru_maxrss, ru.ru_minflt, ru.ru_majflt, ru.ru_inblock,
		ru.ru_oublock, ru.ru_nvcsw, ru.ru_nivcsw);
	rusage_fixup_timevals(NULL, NULL);	/* wait4(..., NULL) */
	printf("null ok\n");
	return bad;
}
EOF
cc=${CC:-cc}
if ! "$cc" -std=gnu99 -Wall -Werror -o "$tmp/t" "$tmp/t.c" -I"$tmp" 2> "$tmp/cc.err"; then
	bad "harness does not build: $(head -5 "$tmp/cc.err")"
else
	out=$("$tmp/t"); rc=$?
	[ "$rc" = 0 ] && ok "the kernel's 72 bytes end exactly at the end of the libc struct" ||
		bad "window: $out"
	echo "$out" | grep -qx 'old user 2429042615h 10m 56s' &&
		ok "the old hand-over reproduces the board's 2429042615h 10m 56s" ||
		bad "old: $(echo "$out" | grep '^old')"
	echo "$out" | grep -qx 'new utime 0.002036 stime 1.500000 maxrss 1234 minflt 77 majflt 3 inblock 8 oublock 9 nvcsw 11 nivcsw 12' &&
		ok "patched: both timevals (with ru_stime.tv_usec) and the long fields are right" ||
		bad "new: $(echo "$out" | grep '^new')"
	echo "$out" | grep -qx 'null ok' && ok "a NULL rusage is left alone" ||
		bad "NULL rusage"
fi

# getrusage() gets the same treatment, and the wait4 syscall path no
# longer fills ru_stime.tv_usec from the seconds word.
grep -q '^+int getrusage(__rusage_who_t who, struct rusage \*usage)' "$patch" &&
	grep -q '^+		usage->ru_stime = (struct timeval){ .tv_sec = r32\[2\], .tv_usec = r32\[3\] };' "$patch" &&
	ok "getrusage converts too" || bad "getrusage conversion missing from the patch"
grep -q '^-		struct timeval tv_stime = {.tv_sec = __rusage\[2\], .tv_usec = __rusage\[2\]};' "$patch" &&
	ok "the r32[2]-for-usec slip of the wait4 path is replaced" ||
	bad "the old wait4 syscall path is not replaced"

if [ "$fails" -gt 0 ]; then
	echo "FAILED: $fails checks"
	exit 1
fi
echo "PASS"
