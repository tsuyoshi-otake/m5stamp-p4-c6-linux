// SPDX-License-Identifier: GPL-2.0-only
/* Disposable RV32 M3-lab guests only. Adjusts the guest wall clock. */
#if !defined(__riscv) || __riscv_xlen != 32 || !defined(NTP_GUEST_TEST)
#error "Disposable P4 guest only"
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int64_t us(int clock)
{
	struct timespec t;
	if (clock_gettime(clock, &t)) exit(2);
	return t.tv_sec*1000000LL + t.tv_nsec/1000;
}
static int64_t now(void) { return us(CLOCK_MONOTONIC); }
static void stamp(unsigned char *p, int64_t t)
{
	uint32_t seconds = htonl(t/1000000 + 2208988800ULL);
	uint32_t frac = htonl(((uint64_t)(t % 1000000) << 32) / 1000000);
	memcpy(p, &seconds, 4);
	memcpy(p+4, &frac, 4);
}
static int pool(void)
{
	char buf[512];
	int fd = open("/sys/kernel/board/nommu_pool", O_RDONLY | O_CLOEXEC);
	int n = read(fd, buf, sizeof(buf)-1);
	if (n < 0 || close(fd)) exit(3);
	buf[n] = 0;
	const char *p = strstr(buf, "\nused ");
	if (!p) exit(3);
	return atoi(p + 6);
}
static pid_t launch(int old)
{
	pid_t c = vfork();
	if (!c) {
		if (old) execl("/usr/sbin/ntpd", "ntpd", "-n", "-q", "-p", "127.0.0.1", (char *)NULL);
		else execl("/ntp-once", "ntp-once", "127.0.0.1", (char *)NULL);
		_exit(127);
	}
	return c;
}
static int measure(int fd, int old, int synced, int trial)
{
	struct timespec wall = {.tv_sec = synced ? 1799999998 : 1704067200};
	if (clock_settime(CLOCK_REALTIME, &wall)) return 4;
	int64_t ref = 1800000000000000LL - now();
	int base = pool(), peak = base, status = 0, replies = 0;
	struct rusage ru = {0};
	int64_t begin = now();
	pid_t child = launch(old);
	if (child < 0) return 5;
	for (;;) {
		pid_t got = wait4(child, &status, WNOHANG, &ru);
		if (got == child) break;
		if (got < 0 && errno != EINTR) return 6;
		if (now() - begin > 25000000) { kill(child, SIGKILL); waitpid(child, NULL, 0); return 7; }
		struct pollfd p = {.fd = fd, .events = POLLIN};
		if (poll(&p,1,1) != 1) continue;
		unsigned char pkt[96], reply[48] = {0x24, 2, 4, 0xec};
		struct sockaddr_in peer;
		socklen_t len = sizeof(peer);
		if (recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&peer, &len) < 48) return 8;
		int used = pool();
		if (used > peak) peak = used;
		stamp(reply+16, ref + now() - 1000000);
		memcpy(reply+24, pkt+40, 8);
		stamp(reply+32, ref + now());
		usleep(2000);
		stamp(reply+40, ref + now());
		if (sendto(fd, reply, 48, 0, (struct sockaddr *)&peer, len) != 48) return 9;
		replies++;
	}
	int64_t end = now();
	long error = (long)(us(CLOCK_REALTIME) - end - ref);
	unsigned long cpu = ((unsigned long)ru.ru_utime.tv_sec+ru.ru_stime.tv_sec)*1000000
		+ ru.ru_utime.tv_usec+ru.ru_stime.tv_usec;
	printf("NTP %d %d %d %d %d %ld %lu %d %d %ld\n", old, synced, trial, status,
		replies, (long)(end - begin), cpu, peak - base, pool() - base, error);
	fflush(stdout);
	return status || !replies ? 10 : 0;
}
int main(int argc, char **argv)
{
	if (argc != 2 || access("/disposable",F_OK)) return 1;
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
				   .sin_port = htons(123)};
	if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr))) return 2;
	/* Establish the probe libc buffers before reading the first baseline. */
	/* -1 includes the cold probe allocations and is kept separately. */
	puts("NTP_START"); fflush(stdout);
	for (int trial=-1; trial<atoi(argv[1]); trial++) {
		for (int old=0; old<2; old++) {
			for (int synced=0; synced<2; synced++) {
				int rc = measure(fd, old, synced, trial);
				if (rc) return rc;
			}
		}
	}
	return 0;
}
