// SPDX-License-Identifier: GPL-2.0-only
/* Test the real worker's ownership checks and the low-memory exec path. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include "watch-io.h"

#define ROOT "resume"
static int code, replace_owner, attempts, waits, recovered;
static int fake_exec(const char *name, char *const args[], char *const env[]);
static int fake_sleep(const struct timespec *delay, struct timespec *left);
#define main worker_main
#define execve fake_exec
#define nanosleep fake_sleep
#include "c6-recover.c"
#undef nanosleep
#undef execve
#undef main

int c6_rebind(int dead)
{
	assert(dead);
	recovered++;
	return 1;
}

static int fake_exec(const char *name, char *const args[], char *const envp[])
{
	assert(!strcmp(name, NETWORK) && !strcmp(args[1], "--c6-finish"));
	assert(!strcmp(args[2], "failed") && !args[3] && !envp[0]);
	attempts++;
	if (replace_owner) assert(!write_text(LOCK, "other\n"));
	errno = code;
	return -1;
}

static int fake_sleep(const struct timespec *delay, struct timespec *left)
{
	(void)left;
	assert(delay->tv_sec == 1);
	waits++;
	return 0;
}

int main(void)
{
	char *args[] = {"worker", "dead", NULL}, *empty[] = {NULL};
	char pid[32], req[96];
	snprintf(pid, sizeof(pid), "%ld\n", (long)getpid());
	snprintf(req, sizeof(req), ROOT "/run/.netapply.pending.req.%ld.0", (long)getpid());
	assert(!mkdir(ROOT, 0700) && !mkdir(ROOT "/run", 0700));
	assert(!mkdir(LOCK_DIR, 0700) && !write_text(LOCK, pid));
	assert(!write_text(req, "country\n"));
	assert(worker_main(2, args, empty) == 1 && !recovered);
	assert(!write_text(req, "c6link\n"));
	assert(!mkdir(ROOT "/run/.c6-stock-restore", 0700));
	assert(worker_main(2, args, empty) == 1 && !recovered);
	assert(!rmdir(ROOT "/run/.c6-stock-restore"));

	code = ENOMEM;
	assert(worker_main(2, args, empty) == 1);
	assert(recovered == 1 && attempts == 3 && waits == 2);
	assert(access(LOCK_DIR, F_OK) && errno == ENOENT && matches(req, "c6link\n"));
	assert(!mkdir(LOCK_DIR, 0700) && !write_text(LOCK, pid));
	code = ENOENT;
	replace_owner = 1;
	assert(worker_main(2, args, empty) == 1);
	assert(attempts == 4 && waits == 2 && matches(LOCK, "other\n"));
	assert(matches(req, "c6link\n"));
	puts("PASS: C6 completion retries and lock handoff");
	return 0;
}
