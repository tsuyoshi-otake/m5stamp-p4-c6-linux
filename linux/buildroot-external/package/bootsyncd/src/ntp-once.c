// SPDX-License-Identifier: GPL-2.0-only
/* Unicast, one-shot IPv4 SNTP for the DHCP STA path. The connected
 * datagram socket filters both source address and port. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SECOND 1000000000LL
#define EPOCH 2208988800ULL
#define FIRST_YEAR 1704067200LL /* 2024 UTC, independent of RTC startup */
#define END_YEAR 4102444800LL   /* 2100 */
#define LIMIT (12 * SECOND)
#define ATTEMPT (2 * SECOND)

static int64_t monotonic(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) _exit(1);
	return t.tv_sec * SECOND + t.tv_nsec;
}

static void encode(unsigned char *p, const struct timespec *t)
{
	uint32_t sec = htonl((uint32_t)(t->tv_sec + EPOCH));
	uint32_t frac = htonl(((uint64_t)t->tv_nsec << 32) / SECOND);
	memcpy(p, &sec, 4);
	memcpy(p + 4, &frac, 4);
}

static int64_t decode(const unsigned char *p)
{
	uint32_t hi, lo;
	memcpy(&hi, p, 4);
	memcpy(&lo, p+4, 4);
	if (!(hi | lo)) return -1;
	/* Select the NTP era using the supported range, even with no RTC. */
	int64_t sec = (int64_t)ntohl(hi) - (int64_t)EPOCH;
	if (sec < FIRST_YEAR) sec += 1LL << 32;
	if (sec >= END_YEAR) return -1;
	return sec * SECOND + ((uint64_t)ntohl(lo) * SECOND >> 32);
}

static int validate(const unsigned char *p, ssize_t len, const unsigned char *sent,
		    int64_t rtt, struct timespec *out)
{
	if (len != 48 || p[0] >> 6 == 3 || (p[0] & 7) != 4 ||
	    ((p[0] >> 3) & 7) < 3 || ((p[0] >> 3) & 7) > 4 ||
	    !p[1] || p[1] > 15 || memcmp(p + 24, sent + 40, 8) ||
	    rtt < 0 || rtt >= ATTEMPT) return -1;
	int64_t recv_time = decode(p + 32), send_time = decode(p + 40);
	if (recv_time < 0 || send_time < recv_time) return -1;
	int64_t flight = rtt - (send_time - recv_time);
	/* Allow 1 ms of server timestamp quantization. */
	if (flight < -1000000) return -1;
	int64_t now = send_time + (flight > 0 ? flight / 2 : 0);
	if (now >= END_YEAR * SECOND) return -1;
	out->tv_sec = now / SECOND;
	out->tv_nsec = now % SECOND;
	return 0;
}

static int resolve(const char *host, struct sockaddr_in *addr)
{
	addr->sin_family = AF_INET;
	addr->sin_port = htons(123);
	if (inet_pton(AF_INET, host, &addr->sin_addr) != 1) {
		struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *result;
		if (getaddrinfo(host, NULL, &hints, &result)) return -1;
		addr->sin_addr = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
		freeaddrinfo(result);
	}
	uint32_t ip = ntohl(addr->sin_addr.s_addr);
	return !ip || (ip >> 24) >= 224 ? -1 : 0;
}

static int query(int fd, int64_t deadline, struct timespec *out)
{
	for (int trial = 0; trial < 3; ++trial) {
		unsigned char req[48] = {0x23}, reply[48];
		struct timespec wall;
		if (clock_gettime(CLOCK_REALTIME, &wall)) return -1;
		encode(req + 40, &wall);
		int64_t start = monotonic(), end = start + ATTEMPT;
		if (start >= deadline) return -1;
		if (end > deadline) end = deadline;
		if (send(fd, req, sizeof(req), 0) != sizeof(req)) return -1;
		for (;;) {
			int64_t left = end - monotonic();
			if (left <= 0) break;
			struct pollfd p = {.fd = fd, .events = POLLIN};
			int rc = poll(&p, 1, (int)((left + 999999) / 1000000));
			if (rc < 0 && errno == EINTR) continue;
			if (rc < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) return -1;
			if (!rc) break;
			ssize_t n = recv(fd, reply, sizeof(reply), MSG_TRUNC);
			int64_t stop = monotonic();
			if (stop < end && !validate(reply, n, req, stop - start, out)) return 0;
			if (n == 48 && !reply[1] && !memcmp(reply+24, req+40, 8)) return -1;
		}
	}
	return -1;
}

static int apply_time(const struct timespec *t)
{
	if (clock_settime(CLOCK_REALTIME, t)) return 1;
#ifdef TAB5
	struct stat st;
	if (!stat("/dev/rtc0", &st) && S_ISCHR(st.st_mode)) {
		execl("/etc/init.d/S02rtc", "S02rtc", "synced", (char *)NULL);
		return 2;
	}
#endif
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 2 || !*argv[1] || !strcmp(argv[1], "none") || strlen(argv[1]) > 253)
		return 1;
	int lock = open("/run/.ntp-once.lock", O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) return 1;
	/* libc DNS resolution can block. A kernel relative alarm also bounds
	 * DNS and each retry together, independently of the wall clock. */
	struct sigaction action = {.sa_handler = SIG_DFL};
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGALRM);
	if (sigaction(SIGALRM, &action, NULL) || sigprocmask(SIG_UNBLOCK, &mask, NULL)) return 1;
	int64_t deadline = monotonic() + LIMIT;
	alarm(12);
	struct sockaddr_in addr = {0};
	if (resolve(argv[1], &addr)) return 1;
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	struct timespec target;
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
	    query(fd, deadline, &target) || monotonic() >= deadline) return 1;
	close(fd);
	alarm(0);
	return apply_time(&target);
}
