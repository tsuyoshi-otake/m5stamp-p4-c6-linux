// SPDX-License-Identifier: GPL-2.0-only
/* Linux host only. Compare both tty paths with an identical exec target. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include "watch-io.h"

static int child_exec(const char *name, char *const args[], char *const envp[])
{
	if (!strcmp(name, "/usr/sbin/console-wait"))
		return execve("./console-wait", args, envp);
	assert(!strcmp(name, "/bin/sh"));
	return execve("./probe", args, envp);
}
#define main unused_init
#define execve child_exec
#define socket(domain, type, protocol) (-1)
#include "init.c"
#undef socket
#undef execve
#undef main

static uint64_t ns(void)
{
	struct timespec now;
	assert(!clock_gettime(CLOCK_MONOTONIC, &now));
	return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static void expect(int fd, const char *token)
{
	char buf[256];
	for (size_t n = 0; n + 1 < sizeof(buf); ++n) {
		assert(read(fd, buf+n, 1) == 1);
		buf[n+1] = 0;
		if (strstr(buf, token)) return;
	}
	abort();
}

static void pair_trial(int integrated)
{
	struct table table = { .n = 1, .nc = integrated, .consoles = {{ .fd = -1 }} };
	struct job *j = table.jobs;
	int fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	assert(fd >= 0 && !grantpt(fd) && !unlockpt(fd));
	assert(strlen(ptsname(fd)) < sizeof(j->tty));
	strcpy(j->tty, ptsname(fd));
	j->action = ASKFIRST;
	strcpy(j->command, integrated ? "-/bin/sh" : "-/usr/sbin/console-wait");
	assert(!supervise(&table));
	if (integrated)
		while (table.consoles[0].fd < 0) wait_jobs(&table, now_ms(), 0);
	expect(fd, "press Enter");
	uint64_t start_ns = ns();
	assert(!write_all(fd, "x"));
	while (integrated && !j->pid) wait_jobs(&table, now_ms()+1000, 0);
	expect(fd, "started");
	uint64_t elapsed = ns()-start_ns;
	assert(!write_all(fd, "yz\n"));
	int status;
	assert(j->pid > 0 && waitpid(j->pid, &status, 0) == j->pid && !status);
	close(fd);
	printf("%s %llu\n", integrated ? "new" : "old", (unsigned long long)elapsed);
}

int main(int argc, char **argv, char **envp)
{
	assert(argc == 1);
	if (!strcmp(argv[0], "-/bin/sh")) {
		assert(!write_all(1, "started\n"));
		for (const char *p = "xyz\n"; *p; ++p) assert(getchar() == *p);
		return 0;
	}
	alarm(30);
	assert(!set_mask(EVENTS) && !catch_events());
	environment(envp);
	for (unsigned n = 0; n < 100; ++n) {
		pair_trial(n % 2);
		pair_trial(1 - n % 2);
	}
	return 0;
}
