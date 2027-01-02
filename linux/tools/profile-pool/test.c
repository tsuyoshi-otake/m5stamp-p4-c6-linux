// SPDX-License-Identifier: GPL-2.0-only
/* Exercise real host mappings. The sampled pool counters and clock are fixtures. */
#include <assert.h>
#include <stdio.h>
#include <sys/mman.h>
#include "watch-io.h"

static unsigned live, calls, unmapped, elapsed, changes, inject_after;
static unsigned free_run = 6U << 20;
static const char *fault;
static int fake_open(const char *path, int mode)
{
	assert(!strcmp(path, "/sys/kernel/board/nommu_pool"));
	assert(mode == (O_RDONLY | O_CLOEXEC));
	return 42;
}
static int fake_close(int fd) { assert(fd == 42); return 0; }
static unsigned tick(unsigned sec) { assert(sec == 1 || sec == 8); if (sec == 1) elapsed++; return 0; }

static ssize_t fake_read(int fd, char *buf, size_t size)
{
	assert(fd == 42);
	int bad = fault && (changes + elapsed >= inject_after);
	const char *kind = bad ? fault : "";
	unsigned used = (1U << 20) + live + (!strcmp(kind, "growth") ? 4096 : 0);
	int n = snprintf(buf, size, "total 10485760\nused %u\nlargest_free %u\n"
		"alloc_fail %d\nfallback %d\nuser_denied %d\nsystem_alloc_fail %d\n"
		"user_denied_nofallback 0\nuser_reserve_contig %u\nuser_reserve_total 2097152\n"
		"regions 2\nregion0 0x0 4194304\n", used,
		free_run-live-(!strcmp(kind,"fragment") ? 4096 : 0),
		!strcmp(kind,"fail"), !strcmp(kind,"fallback"), !strcmp(kind,"denied"),
		!strcmp(kind,"system"), !strcmp(kind,"changed") ? 1245184 : 1228800);
	assert(n > 0 && (size_t)n < size);
	return !strcmp(kind,"short") ? n-1 : n;
}

static void *test_map(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	++calls;
	if (fault && !strcmp(fault, "mmap") && changes >= inject_after) return MAP_FAILED;
	void *p = mmap(addr, len, prot, flags, fd, off);
	assert(p != MAP_FAILED);
	live += (len+4095) / 4096 * 4096;
	assert(live <= 503808);
	changes++;
	return p;
}
static int test_unmap(void *addr, size_t len)
{
	assert(live >= (len+4095) / 4096 * 4096);
	live -= (len+4095) / 4096 * 4096;
	unmapped++;
	changes++;
	return munmap(addr, len);
}

#define open fake_open
#define close fake_close
#define read fake_read
#define mmap test_map
#define munmap test_unmap
#define sleep tick
#define main probe_main
#include "probe.c"
#undef main

static int trial(const char *flag, const char *problem, unsigned after)
{
	char *args[] = {"pool-probe", (char *)flag, NULL};
	fault = problem;
	inject_after = after;
	calls = changes = unmapped = elapsed = 0;
	int rc = probe_main(flag ? 2 : 1, args);
	assert(!live);
	return rc;
}

int main(void)
{
	struct sample sample;
	assert(parse(&sample, (char[]){"total 10485760\n"}));
	assert(parse(&sample, (char[]){"used 1\nused 2\n"}));
	assert(parse(&sample, (char[]){"total 18446744073709551616\n"}));
	assert(parse(&sample, (char[]){"used -1\n"}));
	assert(trial(NULL, NULL, 0) == 0 && !calls && !elapsed);
	assert(trial("--unsafe", NULL, 0) == 2 && !calls && !elapsed);
	assert(trial("--exercise", NULL, 0) == 0 && calls == 40 && unmapped == 40);
	assert(trial("--watch", NULL, 0) == 0 && !calls && elapsed == 1800);
	assert(trial("--watch", "system", 12) == 1 && !calls && elapsed == 12);
	const char *faults[] = {"short", "denied", "system", "fail", "fallback",
			"growth", "changed", "fragment", "mmap", NULL};
	for (int i = 0; faults[i]; i++)
		assert(trial("--exercise", faults[i], 2) == 1);
	free_run = CONTIG_MIN + 128 * 1024 + 122 * PAGE;
	assert(trial("--exercise", NULL, 0) == 1 && !calls);
	assert(trial("--exercise", "fail", 0) == 1 && !calls);
	free_run = CONTIG_MIN - PAGE;
	assert(trial("--watch", NULL, 0) == 1 && !elapsed);
	assert(trial("--exercise", "short", 0) == 1 && !calls);
	return 0;
}
