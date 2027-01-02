// SPDX-License-Identifier: GPL-2.0-only
/* pstore holds root-owned regular files. Report metadata only, never open
 * the records or follow links. Use the board's UTC clock and C locale. */
#include "info.h"
#include <linux/fcntl.h>
#include <linux/stat.h>
#include <linux/time_types.h>

#define PSTORE P("/sys/fs/pstore")

struct listing {
	const char *name[128];
	unsigned count, used;
};

static int before(const char *a, const char *b)
{
	while (*a && *a == *b) { ++a; ++b; }
	return (unsigned char)*a < (unsigned char)*b;
}

static int collect(const char *name, void *ctx)
{
	struct listing *list = ctx;
	unsigned i = list->count;
	size_t n = len(name) + 1;
	if (i == sizeof(list->name)/sizeof(*list->name) ||
	    n > 256 || n > sizeof(scratch) - list->used) return 1;
	/* Sort pointers only. The few names in a typical pstore move once. */
	while (i && before(name, list->name[i-1])) {
		list->name[i] = list->name[i-1];
		--i;
	}
	list->name[i] = memcpy(scratch + list->used, name, n);
	list->used += n;
	list->count++;
	return 0;
}

/* Signed width as in printf. Divide in 16-bit pieces so large statx sizes
 * do not pull a general 64-bit division routine into the RV32 image. */
static void column(uint64_t value, int width)
{
	char buf[20];
	unsigned pos = sizeof(buf), hi = value >> 32, lo = value;
	do {
		if (hi) {
			unsigned a = (hi % 10 << 16) | (lo >> 16);
			unsigned b = (a % 10 << 16) | (lo & 65535);
			hi /= 10;
			lo = (a / 10 << 16) | (b / 10);
			buf[--pos] = '0' + b % 10;
		} else {
			buf[--pos] = '0' + lo % 10;
			lo /= 10;
		}
	} while (lo || hi);
	int digits = sizeof(buf) - pos;
	if (width > digits) emit("         ", width - digits);
	emit(buf + pos, digits);
	if (-width > digits) emit("         ", -width - digits);
	out(" ");
}

static void owner(unsigned id)
{
	if (id) column(id, -8);
	else out("root     ");
}

static int leap(unsigned year)
{
	return !(year % 4) && (year % 100 || !(year % 400));
}

static void two(unsigned n)
{
	char pair[2] = {'0' + n / 10, '0' + n % 10};
	emit(pair, 2);
}

static void timestamp(int64_t sec, int64_t now)
{
	static const unsigned char days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	unsigned year = 1970, month = 0;
	if (sec < -11676096000LL || sec > 253402300799LL) {
		out("??? ??  ???? ");
		return;
	}
	/* BusyBox switches to a year after half a year, or 15 min ahead. */
	int recent = now >= sec - 900 && now < sec + 365 * 43200;
	/* Skip whole Gregorian cycles first, bounding the year loop to 400. */
	if (sec < 0) {
		year -= 400;
		sec += 146097LL * 86400;
	}
	while (sec >= 146097LL * 86400) {
		year += 400;
		sec -= 146097LL * 86400;
	}
	for (;;) {
		unsigned span = (365 + leap(year)) * 86400;
		if (sec < span) break;
		sec -= span;
		year++;
	}
	unsigned day = (unsigned)sec / 86400, mins = (unsigned)sec / 60;
	for (; month < 11; ++month) {
		unsigned span = days[month] + (month == 1 && leap(year));
		if (day < span) break;
		day -= span;
	}
	emit(months + 3 * month, 3);
	out(" ");
	column(day + 1, 2);
	if (recent) {
		two(mins / 60 % 24);
		out(":");
		two(mins % 60);
		out(" ");
	} else column(year, 5);
}

static int describe(const char *name, int64_t now)
{
	char path[sizeof(PSTORE "/") + 255];
	memcpy(path, PSTORE "/", sizeof(PSTORE "/") - 1);
	memcpy(path + sizeof(PSTORE "/") - 1, name, len(name) + 1);
	struct statx st;
	if (SC(__NR_statx, AT_FDCWD, path, AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC,
	       STATX_BASIC_STATS, &st, 0) || (st.stx_mode & 0170000) != 0100000) return 0;
	char mode[] = "-rwxrwxrwx ";
	for (unsigned i = 1; i <= 9; i++)
		if (!(st.stx_mode & (1u << (9 - i)))) mode[i] = '-';
	for (unsigned i = 0; i < 3; i++) {
		if (!(st.stx_mode & (04000 >> i))) continue;
		char *x = mode + 3 + 3 * i;
		*x = (*x == '-' ? "SST" : "sst")[i];
	}
	out(mode);
	column(st.stx_nlink, 4);
	owner(st.stx_uid);
	owner(st.stx_gid);
	column(st.stx_size, 9);
	timestamp(st.stx_mtime.tv_sec, now);
	out(name);
	out("\n");
	return 1;
}

void crashes(void)
{
	struct listing list;
	list.count = list.used = 0;
	int rc = entries(PSTORE, collect, &list), shown = 0;
	if (rc >= 0 && list.count) {
		struct __kernel_timespec now;
#ifdef __NR_clock_gettime64
		long clock_nr = __NR_clock_gettime64;
#else
		long clock_nr = __NR_clock_gettime;
#endif
		if (SC(clock_nr, 0, &now, 0, 0, 0, 0)) now.tv_sec = -86400;
		for (unsigned i = 0; i < list.count; i++)
			shown |= describe(list.name[i], now.tv_sec);
	}
	if (rc > 0) out("pstore listing truncated\n");
	else if (!shown) out("no pstore record (or not root / not a pstore image)\n");
}
