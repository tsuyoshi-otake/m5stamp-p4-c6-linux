// SPDX-License-Identifier: GPL-2.0-only
/* Isolated test executable, no socket, address or clock changes. */
#include <time.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "udhcpc-wire.h"
static unsigned ref(unsigned s, const uint8_t *p, unsigned n)
{
	for (unsigned i=0; i<n; ++i)
		s += (unsigned)p[i] << ((i & 1) ? 0 : 8);
	while (s >> 16) s = (s >> 16) + (s & 65535);
	return s;
}

static int check(void)
{
	_Alignas(4) unsigned char buf[1512], guard[1512];
	unsigned x = 23;
	for (unsigned i=0; i<sizeof(buf); ++i) {
		x = x * 1664525u + 1013904223u;
		buf[i] = x >> 24;
	}
	for (unsigned pattern=0; pattern<2; ++pattern) {
		if (pattern) memset(buf, 255, sizeof(buf));
		memcpy(guard, buf, sizeof(buf));
		for (unsigned shift=0; shift<=3; ++shift)
			for (unsigned n=0; n<=1500; n+=(n<64 || n>=1496 ? 1 : 9)) {
				unsigned char *p = buf + 4 + shift;
				unsigned seed = n % 2 ? 0xffff : 1;
				if (sum16(seed, p, n) != ref(seed, p, n)) return 1;
			}
		if (memcmp(guard, buf, sizeof(buf))) return 1;
	}
	return 0;
}

#ifdef TIMING
static unsigned usec(int id)
{
	long long ts[2];
	if (syscall(SYS_clock_gettime64, id, ts)) _exit(9);
	return ts[0]*1000000u + ts[1]/1000;
}
static void emit(const char *fmt, ...)
{
	char buf[96];
	va_list ap;
	va_start(ap, fmt);
	int n=vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n<=0 || (unsigned)n>=sizeof(buf) || write(1,buf,n)!=n) _exit(8);
}
static unsigned cpu, wall;
static void begin(void)
{
	wall=usec(CLOCK_MONOTONIC);
	cpu=usec(CLOCK_PROCESS_CPUTIME_ID);
}
static void end(const char *what)
{
	unsigned c=usec(CLOCK_PROCESS_CPUTIME_ID)-cpu;
	unsigned w=usec(CLOCK_MONOTONIC)-wall;
	emit("RV %d %s %u %u\n", DHCP_SUM_IMPL, what, c, w);
}
#define BATCH 1000
static volatile unsigned sink;

/* A fixed timestamp keeps clock and filesystem I/O out of the log sample.
 * The build script extracts the actual formatter up to its sink. */
static void append_record(const char *buf, size_t n)
{
	__asm__ volatile("" : : "r"(buf) : "memory");
	sink += (unsigned) n;
}
#include "format.inc"

static void timings(void)
{
	_Alignas(4) uint8_t p[FRAME_BYTES];
	struct client c = {.mac = {0, 1, 2, 3, 4, 5}, .xid=42};
	make_frame(p, &c, REQUESTING);
	begin();
	for (unsigned i=0; i<BATCH; ++i) {
		__asm__ volatile("" : : "r"(p) : "memory");
		sink += p[i & 15];
	}
	end("empty");
	begin();
	for (unsigned i=0; i<BATCH; ++i) {
		__asm__ volatile("" : : "r"(p) : "memory");
		sink += sum16(0,p,20) + udp_sum(p,p+20,FRAME_BYTES-20);
	}
	end("sums");
	begin();
	for (unsigned i=0; i<BATCH; ++i) {
		c.xid = i;
		make_frame(p, &c, REQUESTING);
		__asm__ volatile("" : : "r"(p) : "memory");
		sink += read16(p+26);
	}
	end("frames");
	strcpy(host, "stamp-p4");
	char buf[128];
	begin();
	for (unsigned i=0; i<BATCH; ++i) {
		__asm__ volatile("" : : "r"(host) : "memory");
		char *q = copy_text(buf, host);
		q = copy_text(q, "user");
		q = copy_text(q, "notice");
		append_record(buf, q-buf);
	}
	end("copies");
	char msg[] = "<13>Jan  1 00:00:00 test\001 record\n";
	begin();
	for (unsigned i=0; i<BATCH; ++i) {
		__asm__ volatile("" : : "r"(msg) : "memory");
		record(msg);
	}
	end("logs");
	emit("RV %d digest %u\n", DHCP_SUM_IMPL, sink);
}
#endif
int main(void)
{
	if (check()) return 1;
#ifdef TIMING
	timings();
#endif
	return 0;
}
