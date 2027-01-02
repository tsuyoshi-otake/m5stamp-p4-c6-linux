// SPDX-License-Identifier: GPL-2.0-only
/* Measure a real lease callback on lo in a disposable guest only. */
#if !defined(DHCP_GUEST_TEST) || !defined(__riscv) || __riscv_xlen != 32
#error "Only for disposable RV32 P4 guests"
#endif
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
static unsigned us(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(2);
	return (unsigned)t.tv_sec * 1000000u + t.tv_nsec/1000;
}
static int used(int fd)
{
	char data[512];
	ssize_t n = pread(fd, data, sizeof(data)-1, 0);
	if (n < 1) return -1;
	data[n] = 0;
	char *p = strstr(data, "\nused ");
	return p ? atoi(p+6) : -1;
}
int main(int argc, char **argv)
{
	if (argc != 3 || (strcmp(argv[1], "time") && strcmp(argv[1], "mem"))) return 2;
	char *volatile path = !strcmp(argv[2], "old") ? "/lease-old" : "/usr/lib/board/lease-apply";
	char *args[] = {path, "bound", NULL};
	char *vars[] = {"interface=lo", "ip=127.0.0.1", "subnet=255.255.255.0",
		"domain=lab", "dns=127.0.0.2", "PATH=/sbin:/usr/sbin:/bin:/usr/bin",
		"HOME=/", "lease=3600", NULL};
	int pool = open("/sys/kernel/board/nommu_pool", O_RDONLY | O_CLOEXEC);
	int base = used(pool), peak = base, count = 0, mem = !strcmp(argv[1], "mem");
	if (base < 0) return 2;
	unsigned start = us();
	pid_t pid = vfork();
	if (!pid) { execve(path, args, vars); _exit(127); }
	if (pid < 0) return 2;
	int status;
	struct rusage ru = {0};
	for (;;) {
		pid_t child = wait4(pid, &status, mem ? WNOHANG : 0, &ru);
		if (child == pid) break;
		if (child < 0) {
			if (errno == EINTR) continue;
			return 2;
		}
		int n = used(pool);
		if (n < 0) return 2;
		if (peak < n) peak = n;
		++count;
	}
	unsigned elapsed = us()-start;
	unsigned long cpu = ((unsigned long)ru.ru_utime.tv_sec+ru.ru_stime.tv_sec)*1000000
		+ ru.ru_utime.tv_usec + ru.ru_stime.tv_usec;
	printf("LEASE %s %s %u %lu %d %d %d %d\n",
		argv[2], argv[1], elapsed, cpu, peak-base, count, used(pool)-base, status);
	return status != 0;
}
