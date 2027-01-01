// SPDX-License-Identifier: GPL-2.0-only
/* Test the missing-interface path without configuring host networking. */
#include <assert.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static int have_link, binds, reads, closes, delays, fail_bind, fail_read;
static int event_socket(int family, int type, int protocol)
{
	assert(family == AF_NETLINK && type == SOCK_RAW && protocol == NETLINK_ROUTE);
	return 42;
}

static int subscribe(int fd, const struct sockaddr *sa, socklen_t len)
{
	const struct sockaddr_nl *nl = (const struct sockaddr_nl *)sa;
	assert(fd == 42 && len == sizeof(*nl));
	assert(nl->nl_family == AF_NETLINK && nl->nl_groups == RTMGRP_LINK);
	binds++;
	return fail_bind ? -1 : 0;
}

static int lookup(int fd, unsigned long request, struct ifreq *ifr)
{
	assert(fd == 5 && request == SIOCGIFINDEX && binds);
	ifr->ifr_ifindex = 7;
	return have_link ? 0 : -1;
}

static int receive_event(int fd)
{
	assert(fd == 42);
	reads++;
	if (fail_read)
		return -1;
	/* An unrelated event comes first. */
	if (reads == 2)
		have_link = 1;
	return 16;
}

static int release_socket(int fd) { assert(fd == 42); ++closes; return 0; }
static void delay(unsigned seconds) { assert(seconds == 5); ++delays; }

#define socket event_socket
#define bind subscribe
#define ioctl lookup
#define recvfrom(fd, ...) ((fd) == 42 ? receive_event(fd) : recvfrom(fd, __VA_ARGS__))
#define sleep delay
#define close release_socket
#define main responder_main
#include "mdnsd.c"
#undef main

int main(void)
{
	wait_for_interface(5);
	assert(binds == 1 && reads == 2 && closes == 1 && !delays);
	/* Link appeared during subscription. Do not block on another event. */
	wait_for_interface(5);
	assert(binds == 2 && reads == 2 && closes == 2 && !delays);
	have_link = 0;
	fail_bind = 1;
	wait_for_interface(5);
	assert(closes == 3 && delays == 1);
	fail_bind = 0;
	fail_read = 1;
	wait_for_interface(5);
	assert(closes == 4 && delays == 2);
	return 0;
}
