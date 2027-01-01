// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal mDNS responder (#25): answers A queries for <hostname>.local with
 * the current IPv4 address of one interface.  No service discovery, no
 * probing, no cache.  mdnsd/avahi need fork() and do not build for NOMMU.
 *
 * usage: mdnsd [-i IFNAME] [-p PORT]
 */
#include <stdint.h>
#include <linux/rtnetlink.h>
#ifdef MDNS_RV32
#include "mdns-rv32.h"
#else
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define error_text(s) perror(s)
#define already_joined(rc) ((rc) < 0 && errno == EADDRINUSE)
#define hostname gethostname
static void retry_delay(void) { sleep(5); }
#endif

#define MDNS_ADDR htonl(0xe00000fbU) /* 224.0.0.251 */
#define TYPE_A 1
#define TYPE_ANY 255
#define CLASS_IN 1
#define TTL_S 120

/* Static buffers keep the 4 KB bFLT stack free. */
static uint8_t rx[1500];
static uint8_t tx[512];

static char ifname[IFNAMSIZ] = "wlan0";
static int port = 5353;

static int if_ipv4(int fd, struct in_addr *out)
{
	struct ifreq ifr;

	memset(&ifr, 0, sizeof(ifr));
	memcpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name));
	if (ioctl(fd, SIOCGIFADDR, &ifr) < 0)
		return -1;
	*out = ((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr;
	return out->s_addr ? 0 : -1;
}

static int interface_index(int fd)
{
	struct ifreq ifr = {0};

	memcpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name));
	return ioctl(fd, SIOCGIFINDEX, &ifr) < 0 ? 0 : ifr.ifr_ifindex;
}

/* Subscribe before rechecking the interface, so a late C6 registration
 * cannot be lost between the check and recvfrom. No timer while absent.
 * This socket exists only while waiting for the interface. */
static void wait_for_interface(int fd)
{
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK, .nl_groups = RTMGRP_LINK };
	int events = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);

	if (events >= 0 && bind(events, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
		while (!interface_index(fd)) {
			if (recvfrom(events, rx, sizeof(rx), 0, NULL, NULL) <= 0)
				break;
		}
		close(events);
		if (interface_index(fd))
			return;
	} else if (events >= 0) {
		close(events);
	}
	/* Preserve the original retry interval if netlink is unavailable. */
	retry_delay();
}

static int join_group(int fd, int index)
{
	struct ip_mreqn mreq = {0};
	int rc;

	mreq.imr_multiaddr.s_addr = MDNS_ADDR;
	mreq.imr_ifindex = index;
	rc = setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
	if (rc < 0 && !already_joined(rc))
		return -1;
	setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &mreq, sizeof(mreq));
	return 0;
}

/* DNS compares ASCII labels case-insensitively. */
static unsigned char fold(unsigned char c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int matches(const char *q, const char *host)
{
	const char *suffix = ".local";

	while (*host)
		if (fold(*q++) != fold(*host++))
			return 0;
	while (*suffix)
		if (fold(*q++) != *suffix++)
			return 0;
	return !*q;
}

/*
 * Read the question name at rx[*off] into dotted form.  Questions are not
 * compressed in practice; a pointer makes us skip the packet.
 */
static int read_name(size_t len, size_t *off, char *name, size_t cap)
{
	size_t o = *off, n = 0;

	for (;;) {
		uint8_t l;

		if (o >= len)
			return -1;
		l = rx[o++];
		if (!l)
			break;
		if (l & 0xc0 || o + l > len || n + l + 2 > cap)
			return -1;
		if (n)
			name[n++] = '.';
		memcpy(name + n, rx + o, l);
		n += l;
		o += l;
	}
	name[n] = '\0';
	*off = o;
	return 0;
}

static size_t put_name(uint8_t *p, const char *host)
{
	size_t n = 0, l = strlen(host);

	p[n++] = (uint8_t)l;
	memcpy(p + n, host, l);
	n += l;
	p[n++] = 5;
	memcpy(p + n, "local", 5);
	n += 5;
	p[n++] = 0;
	return n;
}

static void put16(uint8_t *p, unsigned int v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

int main(int argc, char **argv)
{
	struct sockaddr_in sa;
	int fd, one = 1, joined = 0;

	for (int i = 1; i < argc; ++i) {
		const char *opt = argv[i], *arg;
		if (opt[0] != '-' || (opt[1] != 'i' && opt[1] != 'p'))
			return 2;
		arg = opt[2] ? opt + 2 : argv[++i];
		if (!arg || !*arg)
			return 2;
		if (opt[1] == 'i') {
			size_t n = strlen(arg);
			if (n >= sizeof(ifname))
				return 2;
			memcpy(ifname, arg, n + 1);
		} else {
			port = 0;
			while (*arg) {
				if (*arg < '0' || *arg > '9')
					return 2;
				port = 10 * port + (*arg++ - '0');
				if (port > 65535)
					return 2;
			}
			if (!port)
				return 2;
		}
	}

	fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		error_text("mdnsd: socket");
		return 1;
	}
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)port);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		error_text("mdnsd: bind");
		return 1;
	}
	{
		int ttl = 255;

		setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
	}

	for (;;) {
		struct sockaddr_in from, to;
		socklen_t fl = sizeof(from);
		struct in_addr ip;
		char host[64], q[256];
		size_t off, len, n;
		unsigned int qd, i, id;
		int r;
		int match = 0, unicast;
		const char *answer = host;

		/* wlan0 may come and go with S40network reloads. */
		if (!joined) {
			int index = interface_index(fd);
			if (!index) {
				wait_for_interface(fd);
				continue;
			}
			if (join_group(fd, index) == 0) {
				joined = 1;
			} else {
				retry_delay();
				continue;
			}
		}
		r = recvfrom(fd, rx, sizeof(rx), 0, (struct sockaddr *)&from, &fl);
		if (r < 12)
			continue;
		len = (size_t)r;
		/* Only standard queries. */
		if (rx[2] & 0xf8)
			continue;
		id = (unsigned int)rx[0] << 8 | rx[1];
		qd = (unsigned int)rx[4] << 8 | rx[5];
		if (hostname(host, sizeof(host)) < 0)
			continue;
		host[sizeof(host) - 1] = '\0';
		/* A DNS label is at most 63 bytes. */
		if (!host[0] || strlen(host) > 63)
			continue;

		off = 12;
		for (i = 0; i < qd; i++) {
			unsigned int type, cls;

			if (read_name(len, &off, q, sizeof(q)) < 0 || off + 4 > len)
				break;
			type = (unsigned int)rx[off] << 8 | rx[off + 1];
			cls = ((unsigned int)rx[off + 2] << 8 | rx[off + 3]) & 0x7fff;
			off += 4;
			if (cls == CLASS_IN && (type == TYPE_A || type == TYPE_ANY) &&
			    matches(q, host)) {
				match = 1;
				break;
			}
		}
		if (!match)
			continue;
		if (if_ipv4(fd, &ip) < 0) {
			/* Interface lost its address: rejoin once it is back. */
			joined = 0;
			continue;
		}

		/* A query from a port other than the mDNS port is a legacy unicast query:
		 * answer to the sender, echo the ID and the question. */
		unicast = ntohs(from.sin_port) != port;
		memset(tx, 0, 12);
		n = 12;
		put16(tx + 2, 0x8400);
		put16(tx + 6, 1);
		if (unicast) {
			put16(tx, id);
			put16(tx + 4, 1);
			n += put_name(tx + n, answer);
			put16(tx + n, TYPE_A);
			put16(tx + n + 2, CLASS_IN);
			n += 4;
		}
		n += put_name(tx + n, answer);
		put16(tx + n, TYPE_A);
		put16(tx + n + 2, unicast ? CLASS_IN : 0x8000 | CLASS_IN);
		tx[n + 4] = 0;
		tx[n + 5] = 0;
		put16(tx + n + 6, TTL_S);
		put16(tx + n + 8, 4);
		memcpy(tx + n + 10, &ip, 4);
		n += 14;

		if (unicast) {
			to = from;
		} else {
			memset(&to, 0, sizeof(to));
			to.sin_family = AF_INET;
			to.sin_port = htons((uint16_t)port);
			to.sin_addr.s_addr = MDNS_ADDR;
		}
		sendto(fd, tx, n, 0, (struct sockaddr *)&to, sizeof(to));
	}
}
