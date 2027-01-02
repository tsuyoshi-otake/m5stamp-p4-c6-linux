// SPDX-License-Identifier: GPL-2.0-only
/* Synthetic transport and clocks. No real DNS, sockets or clock writes. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <errno.h>
#include <stdint.h>
#include <netdb.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int64_t ticks;
static int sends, replies, drop, writes, fail_clock, rtc, rtc_writes;
static unsigned char last_req[48];
static int fake_time(clockid_t id, struct timespec *t)
{
	assert(id == CLOCK_MONOTONIC || id == CLOCK_REALTIME);
	t->tv_sec = ticks / 1000000000;
	t->tv_nsec = ticks % 1000000000;
	return 0;
}
static int fake_set(clockid_t id, const struct timespec *t)
{
	assert(id == CLOCK_REALTIME && t->tv_sec >= 1704067200);
	++writes;
	return fail_clock;
}
static int fake_dns(const char *name, const char *service, const struct addrinfo *hints,
		    struct addrinfo **res)
{
	assert(!strcmp(name, "bad.test") && !service && hints->ai_family == AF_INET && res);
	return EAI_NONAME;
}
static int fake_stat(const char *path, struct stat *st)
{
	assert(!strcmp(path, "/dev/rtc0"));
	st->st_mode = S_IFCHR;
	return rtc ? 0 : -1;
}
static int fake_exec(const char *path, const char *arg0, const char *arg1, char *end)
{
	assert(!strcmp(path, "/etc/init.d/S02rtc") && !strcmp(arg0, "S02rtc"));
	assert(!strcmp(arg1, "synced") && !end);
	++rtc_writes;
	return -1;
}
static ssize_t fake_send(int fd, const void *s, size_t n, int flags)
{
	assert(fd == 55 && n == sizeof(last_req) && !flags);
	memcpy(last_req, s, n);
	assert(last_req[0] == 0x23);
	++sends;
	return n;
}
static int fake_poll(struct pollfd *p, nfds_t count, int ms)
{
	assert(count == 1 && p->fd == 55 && ms > 0 && ms <= 2000);
	if (drop || sends == 1) {
		ticks += ms * 1000000LL;
		return 0;
	}
	ticks += 20000000;
	p->revents = POLLIN;
	return 1;
}
static ssize_t fake_recv(int, void *, size_t, int);
#define clock_gettime fake_time
#define clock_settime fake_set
#define send fake_send
#define recv fake_recv
#define poll fake_poll
#define getaddrinfo fake_dns
#define execl fake_exec
#define stat(p, s) fake_stat(p, s)
#define main ntp_main
#define TAB5
#include "ntp-once.c"
#undef main

static ssize_t fake_recv(int fd, void *buf, size_t n, int flags)
{
	assert(fd == 55 && flags == MSG_TRUNC && n == 48);
	unsigned char *packet = buf;
	memset(packet, 0, n);
	packet[0] = 0x24;
	packet[1] = 3;
	memcpy(packet + 24, last_req + 40, 8);
	if (!replies++) packet[30] ^= 1; /* stale response, same peer */
	struct timespec server = {.tv_sec = 1800000000};
	encode(packet + 32, &server);
	encode(packet + 40, &server);
	return 48;
}

int main(void)
{
	struct sockaddr_in addr = {0};
	assert(resolve("bad.test", &addr));
	assert(resolve("224.0.0.1", &addr));
	assert(!resolve("192.0.2.1", &addr) && addr.sin_port == htons(123));
	struct timespec result;
	drop = 1;
	assert(query(55, LIMIT, &result) && sends == 3 && ticks == 6*SECOND && !writes);
	sends = drop = 0;
	assert(query(55, ticks+1000000, &result) && sends == 1 && ticks == 6*SECOND+1000000);
	sends = 0;
	assert(!query(55, ticks+LIMIT, &result) && sends == 2 && replies == 2);
	assert(result.tv_sec == 1800000000 && result.tv_nsec == 20000000 && !writes);
	unsigned char packet[48];
	fake_recv(55, packet, 48, MSG_TRUNC);
	assert(validate(packet, 47, last_req, 0, &result));
	assert(validate(packet, 49, last_req, 0, &result));
	assert(validate(packet, 48, last_req, ATTEMPT, &result));
	int bad[] = {0xe4,0x23,0x2c,0x14};
	for (unsigned i = 0; i < sizeof(bad)/sizeof(*bad); i++) {
		packet[0] = bad[i];
		assert(validate(packet, 48, last_req, 0, &result));
	}
	packet[0] = 0x1c;
	for (int stratum = 0; stratum <= 16; stratum += 16) {
		packet[1] = stratum;
		assert(validate(packet, 48, last_req, 0, &result));
	}
	packet[1] = 1;
	assert(!validate(packet,48,last_req,0,&result));
	struct timespec date = {.tv_sec = FIRST_YEAR - 1};
	encode(packet+40, &date);
	assert(validate(packet,48,last_req,0,&result));
	date.tv_sec = END_YEAR;
	encode(packet+40, &date);
	assert(validate(packet,48,last_req,0,&result));
	memset(packet+40, 0, 8);
	assert(validate(packet,48,last_req,0,&result));
	date.tv_sec = 2200000000LL; /* post-2036 era */
	encode(packet+32, &date); encode(packet+40, &date);
	assert(!validate(packet,48,last_req,0,&result) && result.tv_sec == date.tv_sec);
	++date.tv_sec; encode(packet+32, &date);
	assert(validate(packet,48,last_req,0,&result) && !writes);
	rtc = fail_clock = 1;
	assert(apply_time(&result) == 1 && writes == 1 && !rtc_writes);
	rtc = fail_clock = 0;
	assert(!apply_time(&result) && writes == 2 && !rtc_writes);
	rtc = 1;
	assert(apply_time(&result) == 2 && writes == 3 && rtc_writes == 1);
	puts("PASS: NTP source mode, era, timeouts, duplicates, DNS and RTC branches");
}
