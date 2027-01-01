/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef MDNS_RV32_H
#define MDNS_RV32_H
/* Freestanding Linux ABI for the static NOMMU build. Socket structures
 * and syscall numbers come from the target's headers. */
#include <stddef.h>
#include <asm/errno.h>
#include <linux/if.h>
#include <linux/in.h>
#include <linux/sockios.h>
#include <linux/time_types.h>
#include <linux/utsname.h>

int mdns_socket(int, int, int);
int mdns_bind(int, const void *, unsigned);
int mdns_setsockopt(int, int, int, const void *, unsigned);
int mdns_ioctl(int, unsigned, void *);
int mdns_uname(struct new_utsname *);
int mdns_recvfrom(int, void *, unsigned, int, void *, unsigned *);
int mdns_sendto(int, const void *, unsigned, int, const void *, unsigned);
int mdns_close(int);
int mdns_clock_nanosleep(int, int, const struct __kernel_timespec *, void *);
int mdns_write(int, const char *, unsigned);

#define socket mdns_socket
#define bind mdns_bind
#define setsockopt mdns_setsockopt
#define ioctl mdns_ioctl
#define recvfrom mdns_recvfrom
#define sendto mdns_sendto
#define close mdns_close
#define htons(x) __builtin_bswap16(x)
#define ntohs(x) __builtin_bswap16(x)
#define htonl(x) __builtin_bswap32(x)
#define error_text(s) ((void)mdns_write(2, s "\n", sizeof(s)))
#define already_joined(rc) ((rc) == -EADDRINUSE)

static void retry_delay(void)
{
	const struct __kernel_timespec delay = { 5, 0 };
	(void)mdns_clock_nanosleep(1 /* CLOCK_MONOTONIC */, 0, &delay, NULL);
}

static int hostname(char *out, size_t size)
{
	struct new_utsname u;
	if (mdns_uname(&u) < 0)
		return -1;
	for (size_t i = 0; i < size; ++i)
		if (!(out[i] = u.nodename[i]))
			return 0;
	return -1;
}

/* Also used by the compiler for structure copies/initializers. */
void *memcpy(void *dst, const void *src, size_t n)
{
	for (size_t i = 0; i < n; ++i)
		((unsigned char *)dst)[i] = ((const unsigned char *)src)[i];
	return dst;
}

void *memset(void *dst, int v, size_t n)
{
	for (size_t i = 0; i < n; ++i)
		((unsigned char *)dst)[i] = v;
	return dst;
}

static size_t strlen(const char *s)
{
	size_t n = 0;
	while (s[n]) ++n;
	return n;
}
#endif
