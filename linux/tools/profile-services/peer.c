// SPDX-License-Identifier: GPL-2.0-only
/* Disposable RV32 P4 guest only. No interface or destination arguments.
 * IPv4 DHCP client traffic stays on lo. AF_PACKET receives loopback
 * replies from servers that bypass UDP for pre-configuration broadcasts. */
#if !defined(DHCP_GUEST_TEST) || !defined(__riscv) || __riscv_xlen != 32
#error "Only build for a disposable ESP32-P4 guest with -DDHCP_GUEST_TEST"
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <linux/if_ether.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static const char *step = "init";
static int udp, packets;
static unsigned prefix;
static uint32_t server;
static unsigned char mac[6] = {2,0,0,0xfe,0x60,1};
static uint32_t xid = 0x50340001;
static void require(int yes, const char *condition)
{
	if (!yes) {
		printf("DPEER FAIL /%u %s %s errno=%d\n", prefix, step, condition, errno);
		exit(1);
	}
}

static void setup(void)
{
	struct ifreq r = { .ifr_name = "lo" };
	udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	require(udp >= 0, "UDP");
	require(!ioctl(udp, SIOCGIFFLAGS, &r) && (r.ifr_flags & IFF_LOOPBACK) &&
		(r.ifr_flags & IFF_UP), "lo-up");
	require(!ioctl(udp, SIOCGIFADDR, &r), "lo-ip");
	struct sockaddr_in ip;
	memcpy(&ip, &r.ifr_addr, sizeof(ip));
	server = ntohl(ip.sin_addr.s_addr);
	require(server == 0x7f000001 || server == 0xc0a80401, "lo-address");
	require(!setsockopt(udp, SOL_SOCKET, SO_BINDTODEVICE, "lo", 3), "lo-only");
	struct sockaddr_in local = { .sin_family = AF_INET, .sin_port = htons(68) };
	require(!bind(udp, (struct sockaddr *)&local, sizeof(local)), "UDP68");
	require(!ioctl(udp, SIOCGIFINDEX, &r), "lo-index");
	struct sockaddr_ll link = { .sll_family = AF_PACKET, .sll_ifindex = r.ifr_ifindex,
		.sll_protocol = htons(ETH_P_IP) };
	packets = socket(AF_PACKET, SOCK_DGRAM, 0);
	require(packets >= 0 && !bind(packets, (struct sockaddr *)&link, sizeof(link)), "lo-rx");
}

static void put(unsigned char *p, uint32_t n)
{
	n = htonl(n);
	memcpy(p, &n, 4);
}

static uint32_t get(const unsigned char *p)
{
	uint32_t n;
	memcpy(&n, p, 4);
	return ntohl(n);
}

static void send_message(int type, uint32_t client, uint32_t requested, int selecting)
{
	unsigned char buf[300] = {1,1,6};
	put(buf + 4, xid);
	if (!client) buf[10] = 0x80;
	put(buf + 12, client);
	memcpy(buf + 28, mac, 6);
	put(buf + 236, 0x63825363);
	unsigned char *p = buf + 240;
	*p++ = 53; *p++ = 1; *p++ = type;
	if (requested) { *p++ = 50; *p++ = 4; put(p, requested); p += 4; }
	if (selecting) { *p++ = 54; *p++ = 4; put(p, server); p += 4; }
	if (type != 7) {
		*p++ = 55; *p++ = 4; *p++ = 1; *p++ = 3; *p++ = 6; *p++ = 51;
		*p++ = 12; *p++ = 4; memcpy(p, "lab1", 4); p += 4;
	}
	*p = 255;
	struct sockaddr_in dst = { .sin_family = AF_INET, .sin_port = htons(67),
		.sin_addr.s_addr = htonl(server) };
	require(sendto(udp, buf, sizeof(buf), 0, (struct sockaddr *)&dst, sizeof(dst)) ==
		(ssize_t)sizeof(buf), "send");
}

static unsigned milliseconds(void)
{
	struct timespec t;
	require(!clock_gettime(CLOCK_MONOTONIC, &t), "clock");
	return (unsigned)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint32_t receive_message(int want)
{
	struct pollfd fds[2] = { { .fd = udp, .events = POLLIN },
				   { .fd = packets, .events = POLLIN } };
	unsigned since = milliseconds();
	for (;;) {
		unsigned elapsed = milliseconds() - since;
		require(elapsed < 8000, "deadline");
		int rc = poll(fds, 2, 8000 - elapsed);
		if (rc < 0 && errno == EINTR) continue;
		require(rc > 0, "reply-timeout");
		unsigned char buf[1024], *p = buf;
		int raw = !(fds[0].revents & POLLIN);
		struct sockaddr_storage from;
		socklen_t flen = sizeof(from);
		int n = recvfrom(fds[raw].fd, buf, sizeof(buf), MSG_DONTWAIT,
				 (struct sockaddr *)&from, &flen);
		if (n < 0) continue;
		if (raw) {
			if (n < 28 || p[0] != 0x45 || p[9] != 17 ||
			    get(p + 12) != server || get(p + 20) != (67U << 16 | 68U)) continue;
			p += 28;
			n -= 28;
		} else {
			struct sockaddr_in src;
			memcpy(&src, &from, sizeof(src));
			if (src.sin_port != htons(67) || src.sin_addr.s_addr != htonl(server)) continue;
		}
		if (n < 244 || p[0] != 2 || p[1] != 1 || p[2] != 6 ||
		    get(p + 4) != xid || memcmp(p + 28, mac, 6)) continue;
		require(get(p + 236) == 0x63825363, "cookie");
		unsigned type = 0, end = 0;
		uint32_t lease = 0, mask = 0, router = 0, dns = 0, sid = 0;
		for (int i = 240; i < n; ) {
			int code = p[i++];
			if (code == 255) { end = 1; break; }
			if (!code) continue;
			require(i < n, "option-length");
			int len = p[i++];
			require(len <= n-i, "option-data");
			if (code == 53 && len == 1) type = p[i];
			if (code == 54 && len == 4) sid = get(p+i);
			if (code == 51 && len == 4) lease = get(p+i);
			if (code == 1 && len == 4) mask = get(p+i);
			if (code == 3 && len == 4) router = get(p+i);
			if (code == 6 && len == 4) dns = get(p+i);
			i += len;
		}
		if (type == 2 && want == 5) continue; /* same OFFER via second socket */
		require(type == (unsigned)want && end, "reply-type");
		require(sid == server, "server-id");
		uint32_t ip = get(p + 16);
		require(ip >= server + 1 && ip <= server + 19, "pool");
		require(lease == 3600, "lease");
		require(mask == (0xffffffffU << (32-prefix)), "subnet");
		require(router == server && dns == server, "router-dns");
		printf("DPEER /%u %s type=%u last=%u lease=%u options=OK\n",
			prefix, step, type, (unsigned)(ip & 255), (unsigned)lease);
		fflush(stdout);
		return ip;
	}
}

int main(int argc, char **argv)
{
	if (argc != 2 || (strcmp(argv[1], "24") && strcmp(argv[1], "27")) ||
	    access("/sys/kernel/board/nommu_pool", R_OK)) return 2;
	prefix = argv[1][1] == '4' ? 24 : 27;
	setup();
	step = "discover";
	send_message(1, 0, 0, 0);
	uint32_t ip = receive_message(2);
	step = "request";
	send_message(3, 0, ip, 1);
	require(receive_message(5) == ip, "ack-address");
	step = "renew";
	++xid;
	send_message(3, ip, 0, 0);
	require(receive_message(5) == ip, "renew-address");
	step = "release";
	++xid;
	send_message(7, ip, 0, 1);
	sleep(2); /* BusyBox treats expiry == current second as still active */
	++mac[5];
	++xid;
	step = "reoffer";
	send_message(1, 0, ip, 0);
	require(receive_message(2) == ip, "released-address");
	printf("DPEER PASS /%u offer ack renew release-reuse\n", prefix);
	return 0;
}
