#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# All DHCP and ARP I/O is synthetic. No port or interface is opened.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
conf=$linux/m3-lab/rootfs-overlay/etc/udhcpd.conf
sed 's/^opt subnet .*/opt subnet 255.255.255.224/' "$conf" > ap27
sed 's/^end .*/end 192.168.4.31/' ap27 > bad-range
sed 's/^max_leases .*/max_leases 11/' ap27 > bad-limit
cat > test.c <<'C'
#include <assert.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

static int fake_socket(int, int, int);
static int fake_bind(int, const struct sockaddr *, socklen_t);
static ssize_t fake_send(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
static ssize_t fake_recv(int, void *, size_t, int);
static int fake_wait(struct pollfd *, nfds_t, const struct timespec *, const sigset_t *);
static int fake_close(int n) { return n == 500 ? 0 : close(n); }
#define socket fake_socket
#define bind fake_bind
#define sendto fake_send
#define recv fake_recv
#define ppoll fake_wait
#define close fake_close
#define main udhcpd_main
#include "udhcpd.c"
#undef main
#undef close
#undef socket
#undef sendto
#undef recv
#undef ppoll
#undef bind

#define BASE 0xc0a80400u
static uint32_t conflict, checked, dst;
static unsigned probes;
static int error;
static uint8_t arp[28];

static int fake_socket(int domain, int type, int proto)
{
	assert(domain == AF_PACKET && (type & SOCK_DGRAM));
	assert(proto == 0 || proto == htons(ETH_P_ARP));
	return error ? -1 : 500;
}

static int fake_bind(int fd, const struct sockaddr *to, socklen_t len)
{
	const struct sockaddr_ll *a = (const struct sockaddr_ll *)to;
	assert(fd == 500 && len == sizeof(*a) && a->sll_ifindex == 9);
	return 0;
}

static ssize_t fake_send(int fd, const void *buf, size_t n, int flags,
                         const struct sockaddr *to, socklen_t len)
{
	const uint8_t *data = buf;
	assert(!flags);
	if (fd == 501) {
		const struct sockaddr_in *ip = (const struct sockaddr_in *)to;
		assert(len == sizeof(*ip) && ip->sin_port == htons(68));
		dst = ntohl(ip->sin_addr.s_addr);
	} else {
		const struct sockaddr_ll *a = (const struct sockaddr_ll *)to;
		assert(fd == 500 && len == sizeof(*a) && a->sll_ifindex == 9);
		if (a->sll_protocol == htons(ETH_P_ARP)) {
			assert(n == 28 && data[7] == 1 && get32(data + 14) == BASE + 1);
			memcpy(arp, data, n);
			checked = get32(data + 24);
			probes++;
		} else {
			assert(a->sll_protocol == htons(ETH_P_IP));
			assert(n >= 328 && data[0] == 0x45 && data[9] == IPPROTO_UDP);
			if (data[28+10]) {
				for (int k = 0; k < 6; k++) assert(a->sll_addr[k] == 255);
			} else assert(!memcmp(a->sll_addr, data + 28 + 28, 6));
			assert(get32(data + 12) == BASE + 1 && get32(data + 20) == (67U<<16|68));
			assert((size_t)((data[2] << 8) + data[3]) == n);
			unsigned sum = 0;
			for (int k = 0; k < 20; k += 2) sum += (data[k] << 8) + data[k+1];
			while (sum >> 16) sum = (sum >> 16) + (sum & 65535);
			assert(sum == 65535);
			sum = n - 20 + IPPROTO_UDP;
			for (size_t k = 12; k < n; ++k) sum += data[k] << (k % 2 ? 0 : 8);
			while (sum >> 16) sum = (sum >> 16) + (sum & 65535);
			assert(sum == 65535);
			dst = get32(data + 16);
		}
	}
	return n;
}

static int fake_wait(struct pollfd *fds, nfds_t n, const struct timespec *left,
                     const sigset_t *mask)
{
	assert(fds->fd == 500 && n == 1 && mask && left->tv_sec <= 2);
	return checked == conflict;
}

static ssize_t fake_recv(int fd, void *buf, size_t n, int flags)
{
	assert(fd == 500 && n == 28 && flags == 0);
	arp[7] = 2;
	arp[8] = 4;
	put32(arp + 14, checked);
	memcpy(buf, arp, n);
	return n;
}

static int state;
static uint8_t out[REPLY_SIZE];
static size_t exchange(struct server *s, struct request *r, unsigned now, int type)
{
	size_t n = handle(s, r, out, now, &state);
	if (type) {
		assert(n >= 300 && n <= sizeof(out) && out[0] == 2);
		assert(out[242] == type && get32(out + 245) == s->ip);
		assert(get32(out + 4) == r->xid && !memcmp(out + 28, r->mac, 6));
	} else assert(!n);
	return n;
}

static void test_pool(const char *config, uint32_t mask)
{
	struct server s;
	assert(!configure(&s, config));
	assert(s.mask == mask && s.limit == 10 && s.duration == 3600 && s.last == BASE + 20);
	assert(!strcmp(s.iface, "wlan0") && !strcmp(s.file, "/run/udhcpd.leases"));
	s.ip = s.router;
	s.index = 9;
	s.arp = 1;
	strcpy(s.file, "test.leases");

	uint8_t packet[300] = {1,1,6};
	put32(packet + 4, 0x10203040);
	put32(packet + 236, 0x63825363);
	packet[28] = 2;
	packet[33] = 1;
	memcpy(packet + 240, "\x35\1\1\0\14\4a!9z\xff", 11);
	struct request r;
	for (int n = 0; n < 251; ++n) assert(decode(&r, packet, n));
	assert(!decode(&r, packet, sizeof(packet)) && !strcmp(r.name, "a_9z"));
	packet[245] = 99;
	assert(decode(&r, packet, sizeof(packet)));
	packet[245] = 4;
	packet[250] = 53;
	assert(decode(&r, packet, sizeof(packet)));
	packet[250] = 255;
	assert(!decode(&r, packet, sizeof(packet)));
	probes = conflict = 0;
	error = 1;
	exchange(&s, &r, 10, 0);
	error = 0;
	size_t len = exchange(&s, &r, 10, OFFER);
	uint32_t ip = get32(out + 16);
	assert(ip == BASE + 6 && !state && probes == 1);
	assert(get32(out+251) == 3600 && get32(out+257) == mask);
	assert(get32(out+263) == s.ip && get32(out+269) == s.ip);
	assert(!send_reply(&s, 501, &r, out, len) && dst == ip);
	r.flags = 128;
	len = exchange(&s, &r, 11, OFFER);
	assert(probes == 1 && !send_reply(&s, 501, &r, out, len) && dst == 0xffffffff);
	r.type = REQUEST;
	r.server = s.ip + 1;
	r.requested = ip;
	exchange(&s, &r, 12, 0);
	r.server = s.ip;
	r.requested++;
	exchange(&s, &r, 12, NAK);
	assert(!state && !get32(out+16));
	r.requested = ip;
	r.seconds = 99999;
	exchange(&s, &r, 12, ACK);
	assert(state && get32(out+251) == 3600);
	save(&s, 12, 1000);
	uint8_t bytes[45];
	int fd = open(s.file, O_RDONLY);
	assert(fd >= 0 && read(fd, bytes, sizeof(bytes)) == 44);
	close(fd);
	assert(get32(bytes+4) == 1000 && get32(bytes+8) == 3600 && get32(bytes+12) == ip);
	assert(!memcmp(bytes+16, r.mac, 6) && !strcmp((char *)bytes+22, "a_9z"));
	memset(s.leases, 0, sizeof(s.leases));
	restore(&s, 20, 1020);
	assert(s.leases[0].expires == 3600);
	r.flags = r.server = r.requested = 0;
	r.current = ip;
	r.seconds = 1;
	len = exchange(&s, &r, 21, ACK);
	assert(state && get32(out+251) == 60 && s.leases[0].expires == 81);
	assert(!send_reply(&s, 501, &r, out, len) && dst == ip);
	r.type = INFORM;
	exchange(&s, &r, 22, ACK);
	assert(!state && !get32(out+16) && out[249] == 1);
	r.type = RELEASE;
	r.server = s.ip;
	r.mac[5] = 2;
	exchange(&s, &r, 23, 0);
	assert(!state);
	r.mac[5] = 1;
	exchange(&s, &r, 23, 0);
	assert(state && !find(&s, NULL, ip, 23));
	r.mac[5] = 2;
	r.server = r.current = 0;
	r.requested = ip;
	r.type = DISCOVER;
	exchange(&s, &r, 24, OFFER);
	assert(get32(out+16) == ip);
	r.type = DECLINE;
	r.server = s.ip;
	exchange(&s, &r, 25, 0);
	assert(state && zero_mac(s.leases[0].mac));
	r.type = DISCOVER;
	r.server = 0;
	r.mac[5] = 3;
	conflict = r.requested = BASE + 8;
	exchange(&s, &r, 26, OFFER);
	assert(get32(out+16) != conflict && get32(out+16) != ip);
	assert(find(&s, NULL, conflict, 26));
	r.requested = 0;
	for (int i = 4; i <= 10; i++) {
		r.mac[5] = i;
		exchange(&s, &r, 26, OFFER);
	}
	r.mac[5] = 11;
	exchange(&s, &r, 26, 0);
	exchange(&s, &r, 87, OFFER);
	assert(find(&s, NULL, conflict, 87));
	assert(!find(&s, NULL, conflict, 3626));
}

/* Exchange wire images with the station client in a separate translation
 * unit. No synthetic parsing or network activity in the bridge. */
static struct server ap;
int forward_packet(const uint8_t *data, int size, uint8_t *packet)
{
	struct request r;
	assert(!decode(&r, data, size));
	return handle(&ap, &r, packet, 100, &state);
}

void client_session(const char *mask);

static void paired(const char *config, const char *mask)
{
	assert(!configure(&ap, config));
	ap.ip = ap.router;
	client_session(mask);
	assert(!find(&ap, NULL, BASE + 15, 100));
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	struct server s;
	assert(configure(&s, "bad-limit") && configure(&s, "bad-range"));
	test_pool(argv[1], 0xffffff00u);
	test_pool("ap27", 0xffffffe0u);
	paired(argv[1], "mask=24");
	paired("ap27", "mask=27");
	puts("PASS: DHCP SoftAP /24 and /27 state, packet options, ARP, leases and restart");
}
C
cat > client.c <<'C'
#include <assert.h>
#define main udhcpc_main
#include "udhcpc.c"
#undef main

int forward_packet(const uint8_t *, int, uint8_t *);
static void expect(const struct environment *e, const char *item)
{
	for (size_t i = 0; i < e->count; ++i)
		if (!strcmp(e->vars[i], item)) return;
	assert(0 && "missing DHCP hook setting");
}

void client_session(const char *mask)
{
	struct client c = { .name = "wlan0", .xid = 0x50340001,
	                    .mac = {2, 0, 0, 0xfe, 0x60, 1} };
	const enum phase phases[] = { SELECTING, REQUESTING, RENEWING, REBINDING, RELEASED };
	for (unsigned i = 0; i < sizeof(phases)/sizeof(phases[0]); ++i) {
		uint8_t packet[REQUEST_BYTES], response[576];
		struct reply r;
		if (i >= 2) c.xid++;
		request_packet(packet, &c, phases[i]);
		int n = forward_packet(packet, sizeof(packet), response);
		if (phases[i] == RELEASED) { assert(!n); break; }
		assert(n > 0 && parse_reply(&r, &c, response, n));
		assert(r.ip == 0xc0a8040fu && r.server == 0xc0a80401u);
		assert(r.opt[61] && *r.opt[61] == 7 && !memcmp(r.opt[61]+2, c.mac, 6));
		if (phases[i] == SELECTING) {
			assert(r.type == OFFER);
			c.lease.ip = r.ip;
			c.lease.server = r.server;
			continue;
		}
		assert(r.type == ACK);
		struct environment e;
		hook_env(&e, &c, &r);
		expect(&e, "ip=192.168.4.15");
		expect(&e, "lease=3600");
		expect(&e, "router=192.168.4.1");
		expect(&e, "dns=192.168.4.1");
		expect(&e, mask);
	}
}
C
pkg=$linux/buildroot-external/package
"${CC:-cc}" -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Os \
    -I"$pkg/lab-services/src" -I"$pkg/bootsyncd/src" test.c client.c -o test
./test "$conf"
