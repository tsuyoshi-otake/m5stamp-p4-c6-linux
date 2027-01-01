// SPDX-License-Identifier: GPL-2.0-only
/* Disposable guest images only. This invokes S40network start or apply,
 * which can stop networking and reset the radio. Run time and mem
 * separately with the automatic link watcher disabled. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define POOL "/sys/kernel/board/nommu_pool"
#define DONE "/run/.netapply.done"
#define LOCK "/run/.netapply.lock"
#define NETWORK "/etc/init.d/S40network"

static long pool_used(int fd)
{
	char line[512];
	ssize_t n = pread(fd, line, sizeof(line)-1, 0);
	if (n <= 0) return -1;
	line[n] = 0;
	char *p = strstr(line, "\nused ");
	return p ? strtol(p+6, NULL, 10) : -1;
}

static long read_number(const char *file)
{
	char buf[64];
	int fd = open(file, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return errno == ENOENT ? 0 : -1;
	ssize_t n = read(fd, buf, sizeof(buf)-1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	return strtol(buf, NULL, 10);
}

/* All intervals are under 4,294 seconds. Unsigned delta handles wrap. */
static unsigned long now_us(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) {
		puts("NPROBE error=clock");
		exit(2);
	}
	return (unsigned long)t.tv_sec * 1000000UL + (unsigned long)t.tv_nsec / 1000;
}

static unsigned long tv_us(const struct timeval *t)
{
	return (unsigned long)t->tv_sec * 1000000UL + (unsigned long)t->tv_usec;
}

static pid_t launch(char *const args[], int nullfd)
{
	pid_t pid = vfork();
	if (pid == 0) {
		for (int n = 0; n < 3; n++)
			if (dup2(nullfd, n) < 0) _exit(126);
		if (nullfd > 2) close(nullfd);
		execve(NETWORK, args, environ);
		_exit(127);
	}
	return pid;
}

int main(int argc, char **argv)
{
	if (argc < 2 || argc > 3 || (strcmp(argv[1], "time") && strcmp(argv[1], "mem"))) {
		puts("NPROBE error=usage");
		return 2;
	}
	int mem = !strcmp(argv[1], "mem");
	char *args[] = {NETWORK, "apply", argc > 2 ? argv[2] : "c6link", NULL};
	const char *action = args[2];
	if (!strcmp(action, "start")) { args[1] = "start"; args[2] = NULL; }
	int nullfd = open("/dev/null", O_RDWR);
	int pool = open(POOL, O_RDONLY | O_CLOEXEC);
	int locked = !access(LOCK, F_OK);
	long before = read_number(DONE), base = pool_used(pool), high = base;
	if (base < 0 || nullfd < 0 || locked) {
		printf("NPROBE error=preflight base=%ld lock=%d done=%ld\n", base, locked, before);
		return 2;
	}
	long stable = -1, owner = -1;
	unsigned long samples = 0, failures = 0, stable_us = 0;
	unsigned long start = now_us();
	pid_t pid = launch(args, nullfd);
	if (pid < 0) {
		printf("NPROBE error=vfork errno=%d\n", errno);
		return 2;
	}
	int status = 0;
	struct rusage usage = {0};
	for (;;) {
		pid_t r = wait4(pid, &status, mem ? WNOHANG : 0, &usage);
		if (r == pid) break;
		if (r < 0) {
			if (errno == EINTR) continue;
			printf("NPROBE error=wait errno=%d\n", errno);
			return 2;
		}
		long used = pool_used(pool);
		if (used < 0) { failures++; continue; }
		samples++;
		if (used > high) high = used;
		if (!stable_us && (samples & 31) == 1) {
			unsigned long delta = now_us() - start;
			if (delta >= 4000000UL) {
				stable_us = delta;
				stable = used;
				owner = read_number(LOCK "/pid");
			}
		}
	}
	unsigned long elapsed = now_us() - start;
	unsigned long user = tv_us(&usage.ru_utime), sys = tv_us(&usage.ru_stime);
	int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
	long after = read_number(DONE), end = pool_used(pool);
	printf("NPROBE %s %s pid=%ld rc=%d elapsed_us=%lu cpu_us=%lu user_us=%lu sys_us=%lu "
	       "base=%ld peak=%ld extra=%ld stable=%ld stable_extra=%ld stable_us=%lu "
	       "owner=%ld samples=%lu errors=%lu end=%ld done_before=%ld done_after=%ld lock=%d\n",
	       argv[1], action, (long)pid, code, elapsed, user+sys, user, sys,
	       base, mem ? high : -1L, mem ? high-base : -1L, stable, stable < 0 ? -1L : stable-base,
	       stable_us, owner, samples, failures, end, before, after, !access(LOCK,F_OK));
	return code;
}
