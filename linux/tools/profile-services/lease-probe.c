// SPDX-License-Identifier: GPL-2.0-only
/* Measure a real lease callback on lo in a disposable guest only. */
#if !defined(DHCP_GUEST_TEST) || !defined(__riscv) || __riscv_xlen != 32
#error "Only for disposable RV32 P4 guests"
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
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
	if (argc != 2 || (strcmp(argv[1], "time") && strcmp(argv[1], "mem"))) return 2;
	char *volatile path = "/usr/lib/board/lease-apply";
	if (access(path, X_OK)) path = "/usr/share/udhcpc/default.script";
	char *args[] = {path, "bound", NULL};
	char *vars[] = {"interface=lo", "ip=127.0.0.1", "subnet=255.255.255.0",
		"domain=lab", "dns=127.0.0.2", "PATH=/sbin:/usr/sbin:/bin:/usr/bin",
		"HOME=/", "lease=3600", NULL};
	int pool = open("/sys/kernel/board/nommu_pool", O_RDONLY | O_CLOEXEC);
	int base = used(pool), peak = base, count = 0, mem = !strcmp(argv[1], "mem");
	if (base < 0) return 2;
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
	unsigned long us = ((unsigned long)ru.ru_utime.tv_sec+ru.ru_stime.tv_sec)*1000000
		+ ru.ru_utime.tv_usec + ru.ru_stime.tv_usec;
	printf("LEASE %s cpu_us=%lu peak=%d samples=%d retained=%d status=%d\n",
		argv[1], us, peak-base, count, used(pool)-base, status);
	return status != 0;
}
