/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LAB_UDHCPC_WIRE_H
#define LAB_UDHCPC_WIRE_H

/* DHCPv4/BOOTP on Ethernet. Addresses and timers are host-order integers;
 * explicit byte accesses keep unaligned options safe on RV32. */
#include <linux/if_packet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

enum message { DISCOVER = 1, OFFER, REQUEST, DECLINE, ACK, NAK, RELEASE };
enum phase { SELECTING, REQUESTING, BOUND, RENEWING, REBINDING, RELEASED };

struct lease {
	uint32_t ip, server;
	time_t renew, rebind, expire;
};

struct client {
	const char *name, *script;
	unsigned tries, interval, again;
	int foreground, quit, fail, background, release;
	int index;
	uint8_t mac[6];
	uint32_t xid;
	struct lease lease;
};

static unsigned read16(const uint8_t *p)
{
	return (unsigned)p[0] * 256 + p[1];
}

static uint32_t read32(const uint8_t *p)
{
	return (read16(p) << 16) | read16(p + 2);
}

static void store16(uint8_t *p, unsigned v)
{
	p[0] = v >> 8;
	p[1] = v;
}

static void store32(uint8_t *p, uint32_t v)
{
	store16(p, v >> 16);
	store16(p + 2, v);
}

static int get_device(struct client *c)
{
	struct ifreq ifr = {0};
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	strcpy(ifr.ifr_name, c->name);
	int ret = ioctl(fd, SIOCGIFINDEX, &ifr);
	if (!ret) {
		c->index = ifr.ifr_ifindex;
		ret = ioctl(fd, SIOCGIFHWADDR, &ifr);
		if (!ret) memcpy(c->mac, ifr.ifr_hwaddr.sa_data, 6);
	}
	close(fd);
	return ret;
}

/* Listen only while negotiating a lease. Before an IPv4 address is
 * assigned the UDP stack can discard even unicast replies to yiaddr. */
static int open_client(const struct client *c, int unicast)
{
	int fd, one = 1;
	if (unicast) {
		struct sockaddr_in here = { .sin_family = AF_INET, .sin_port = htons(68) };
		fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		if (fd < 0) return -1;
		if (!setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) &&
		    !setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, c->name, strlen(c->name) + 1) &&
		    !bind(fd, (struct sockaddr *)&here, sizeof(here))) return fd;
	} else {
		struct sockaddr_ll here = { .sll_family = AF_PACKET,
			.sll_protocol = htons(0x0800), .sll_ifindex = c->index };
		fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		if (fd < 0) return -1;
		(void)setsockopt(fd, SOL_PACKET, PACKET_AUXDATA, &one, sizeof(one));
		if (!bind(fd, (struct sockaddr *)&here, sizeof(here))) return fd;
	}
	close(fd);
	return -1;
}

/* Experimental on RV32. No word access unless four input bytes remain and
 * the current address is naturally aligned. The default stays bytewise. */
#ifndef DHCP_SUM_IMPL
#define DHCP_SUM_IMPL 0
#endif
#if DHCP_SUM_IMPL < 0 || DHCP_SUM_IMPL > 2
#error Unknown DHCP_SUM_IMPL
#endif
#if DHCP_SUM_IMPL == 2 && (!defined(__riscv) || __riscv_xlen != 32)
#error DHCP_SUM_IMPL=2 requires a Zbb-capable RV32 target
#endif

static unsigned sum16(unsigned sum, const uint8_t *p, unsigned n)
{
#if DHCP_SUM_IMPL != 0
	if (!((uintptr_t)p & 3u)) {
		for (; n >= 4; n -= 4, p += 4) {
			uint32_t w;
			__builtin_memcpy(&w, __builtin_assume_aligned(p, 4), 4);
#if DHCP_SUM_IMPL == 2
			__asm__(".option push\n\t.option arch,+zbb\n\trev8 %0,%1\n\t.option pop"
				: "=r"(w) : "r"(w));
#elif __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
			w = __builtin_bswap32(w);
#endif
			sum += (w & 65535U) + (w >> 16);
		}
	}
#endif
	for (; n >= 2; n -= 2, p += 2) sum += read16(p);
	if (n) sum += (unsigned)*p << 8;
	while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
	return sum;
}

static unsigned udp_sum(const uint8_t *ip, const uint8_t *udp, unsigned n)
{
	return sum16(sum16(n + IPPROTO_UDP, ip + 12, 8), udp, n);
}

#define DHCP_MAGIC 0x63825363U
#define REQUEST_BYTES 316
#define FRAME_BYTES (REQUEST_BYTES + 28)

/* RFC 2131. Only SELECTING's first REQUEST carries options 50 and 54.
 * Renew/rebind identify the existing address in ciaddr. */
static void request_packet(uint8_t *p, const struct client *c, enum phase phase)
{
	int assigned = phase == RENEWING || phase == REBINDING || phase == RELEASED;
	memset(p, 0, REQUEST_BYTES);
	p[0] = 1;
	p[1] = 1;
	p[2] = 6;
	store32(p + 4, c->xid);
	if (assigned) store32(p + 12, c->lease.ip);
	else p[10] = 0x80;
	memcpy(p + 28, c->mac, 6);
	store32(p + 236, DHCP_MAGIC);
	uint8_t *q = p + 240;
	*q++ = 53; *q++ = 1;
	*q++ = phase == SELECTING ? DISCOVER : phase == RELEASED ? RELEASE : REQUEST;
	*q++ = 61; *q++ = 7; *q++ = 1;
	memcpy(q, c->mac, 6);
	q += 6;
	if (phase == REQUESTING) {
		*q++ = 50; *q++ = 4; store32(q, c->lease.ip); q += 4;
	}
	if (phase == REQUESTING || phase == RELEASED) {
		*q++ = 54; *q++ = 4; store32(q, c->lease.server); q += 4;
	}
	if (phase != RELEASED) {
		static const uint8_t want[] = {1, 121, 3, 6, 15, 28, 51, 58, 59, 119};
		*q++ = 57; *q++ = 2; store16(q, 576); q += 2;
		*q++ = 55; *q++ = sizeof(want);
		memcpy(q, want, sizeof(want));
		q += sizeof(want);
	}
	*q = 255;
}

static void make_frame(uint8_t *p, const struct client *c, enum phase phase)
{
	memset(p, 0, 28);
	request_packet(p + 28, c, phase);
	p[0] = 0x45;
	store16(p + 2, FRAME_BYTES);
	p[8] = 64;
	p[9] = IPPROTO_UDP;
	if (phase == REBINDING) store32(p + 12, c->lease.ip);
	store32(p + 16, 0xffffffffU);
	store16(p + 10, ~sum16(0, p, 20));
	store16(p + 20, 68);
	store16(p + 22, 67);
	store16(p + 24, FRAME_BYTES - 20);
	uint16_t sum = ~udp_sum(p, p + 20, FRAME_BYTES - 20);
	store16(p + 26, sum ? sum : 65535);
}

static int transmit(int fd, const struct client *c, enum phase phase)
{
	uint8_t frame[FRAME_BYTES];
	if (phase == RENEWING || phase == RELEASED) {
		struct sockaddr_in dest = { .sin_family = AF_INET,
			.sin_port = htons(67), .sin_addr.s_addr = htonl(c->lease.server) };
		request_packet(frame, c, phase);
		return sendto(fd, frame, REQUEST_BYTES, 0,
			      (struct sockaddr *)&dest, sizeof(dest)) != REQUEST_BYTES;
	}
	struct sockaddr_ll dest = { .sll_family = AF_PACKET, .sll_ifindex = c->index,
		.sll_protocol = htons(0x0800), .sll_halen = 6 };
	memset(dest.sll_addr, 255, 6);
	make_frame(frame, c, phase);
	return sendto(fd, frame, sizeof(frame), 0,
		      (struct sockaddr *)&dest, sizeof(dest)) != sizeof(frame);
}

/* Strip IPv4 + UDP, rejecting fragments, incomplete datagrams and bad
 * checksums. Hardware and loopback may defer checksum completion. */
static int unpack(uint8_t *ip, int n, int deferred)
{
	if (n < 28 || ip[0] >> 4 != 4 || ip[9] != IPPROTO_UDP ||
	    (read16(ip + 6) & 0x3fff)) return 0;
	unsigned h = (ip[0] & 15) * 4, size = read16(ip + 2);
	if (h < 20 || size < h + 8 || size > (unsigned)n || sum16(0, ip, h) != 65535)
		return 0;
	uint8_t *udp = ip + h;
	unsigned len = read16(udp + 4);
	if (read16(udp) != 67 || read16(udp + 2) != 68 || len != size - h ||
	    (!deferred && read16(udp + 6) && udp_sum(ip, udp, len) != 65535)) return 0;
	memmove(ip, udp + 8, len - 8);
	return len - 8;
}

static int receive_reply(int fd, int unicast, uint8_t *buf, size_t cap)
{
	if (unicast) {
		struct sockaddr_in from = {0};
		socklen_t len = sizeof(from);
		int n = recvfrom(fd, buf, cap, MSG_DONTWAIT, (struct sockaddr *)&from, &len);
		return n > 0 && from.sin_port == htons(67) ? n : 0;
	}
	struct iovec iov = { .iov_base = buf, .iov_len = cap };
	union {
		struct cmsghdr align;
		char data[CMSG_SPACE(sizeof(struct tpacket_auxdata))];
	} aux;
	struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1,
		.msg_control = aux.data, .msg_controllen = sizeof(aux.data) };
	int n = recvmsg(fd, &msg, MSG_DONTWAIT);
	if (n <= 0 || (msg.msg_flags & MSG_TRUNC)) return 0;
	struct cmsghdr *ch = CMSG_FIRSTHDR(&msg);
	int deferred = ch && ch->cmsg_level == SOL_PACKET && ch->cmsg_type == PACKET_AUXDATA &&
		ch->cmsg_len >= CMSG_LEN(sizeof(struct tpacket_auxdata)) &&
		(((struct tpacket_auxdata *)CMSG_DATA(ch))->tp_status & TP_STATUS_CSUMNOTREADY);
	return unpack(buf, n, deferred);
}
#endif
