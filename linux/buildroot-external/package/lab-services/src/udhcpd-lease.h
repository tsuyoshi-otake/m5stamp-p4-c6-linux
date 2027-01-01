// SPDX-License-Identifier: GPL-2.0-only
/* DHCPv4 on the local SoftAP. All addresses in state are host order.
 * The packet and lease-file readers deliberately avoid unaligned loads. */
#ifndef LAB_UDHCPD_LEASE_H
#define LAB_UDHCPD_LEASE_H
#include <stdint.h>
#include <string.h>
#include <net/if.h>

enum { DISCOVER = 1, OFFER, REQUEST, DECLINE, ACK, NAK, RELEASE, INFORM };
enum { MAX_LEASES = 10, HOLD = 60, CONFLICT = 3600, REPLY_SIZE = 576 };
struct lease {
	uint64_t expires;
	uint32_t ip;
	uint8_t mac[6];
	char name[20];
};
struct server {
	char iface[IFNAMSIZ], file[160], pidfile[160];
	int index, arp;
	unsigned limit;
	uint8_t mac[6];
	uint32_t first, last, ip, mask, router, dns, duration;
	struct lease leases[MAX_LEASES];
};
struct request {
	uint32_t xid, current, requested, server, seconds;
	uint8_t mac[6], flags, type, idlen;
	const uint8_t *id;
	char name[20];
};

static uint32_t get32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((unsigned)p[2] << 8) | p[3];
}

static void put32(uint8_t *p, uint32_t n)
{
	p[0] = n >> 24; p[1] = n >> 16; p[2] = n >> 8; p[3] = n;
}

static int zero_mac(const uint8_t *mac)
{
	return !memcmp(mac, "\0\0\0\0\0\0", 6);
}

/* Single broadcast domain, Ethernet clients, no relay or static BOOTP entries. */
static int decode(struct request *r, const uint8_t *buf, size_t size)
{
	if (size < 241 || buf[0] != 1 || buf[1] != 1 || buf[2] != 6 ||
	    get32(buf + 24) || (buf[28] & 1) || zero_mac(buf + 28) ||
	    get32(buf + 236) != 0x63825363) return -1;
	memset(r, 0, sizeof(*r));
	r->xid = get32(buf + 4);
	r->flags = buf[10] & 128;
	r->current = get32(buf + 12);
	memcpy(r->mac, buf + 28, 6);
	size_t pos = 240;
	while (pos < size) {
		unsigned key = buf[pos++];
		if (!key) continue;
		if (key == 255) return r->type ? 0 : -1;
		if (pos == size) return -1;
		unsigned n = buf[pos++];
		if (n > size - pos) return -1;
		const uint8_t *v = buf + pos;
		pos += n;
		switch (key) {
		case 53:
			if (n != 1 || r->type || !*v) return -1;
			r->type = *v;
			break;
		case 50: case 51: case 54: {
			uint32_t *field = key == 50 ? &r->requested :
			                  key == 51 ? &r->seconds : &r->server;
			if (n != 4 || *field) return -1;
			*field = get32(v);
			if (!*field && key != 51) return -1;
			break;
		}
		case 12:
			for (unsigned i = 0; i < n && i < sizeof(r->name) - 1; i++) {
				uint8_t c = v[i];
				r->name[i] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				             (c >= '0' && c <= '9') || c == '-' || c == '.' ? c : '_';
			}
			break;
		case 61:
			if (n < 2 || r->id) return -1;
			r->id = v;
			r->idlen = n;
			break;
		}
	}
	return -1;
}

static int in_pool(const struct server *s, uint32_t ip)
{
	return ip >= s->first && ip <= s->last && ip != s->ip;
}

static struct lease *find(struct server *s, const uint8_t *mac, uint32_t ip, uint64_t now)
{
	for (unsigned i = 0; i < s->limit; ++i) {
		struct lease *l = s->leases + i;
		if (l->expires <= now) continue;
		if ((mac && !memcmp(mac, l->mac, 6)) || (ip && ip == l->ip)) return l;
	}
	return NULL;
}

static struct lease *free_slot(struct server *s, uint64_t now)
{
	for (unsigned i = 0; i < s->limit; ++i)
		if (s->leases[i].expires <= now) return s->leases + i;
	return NULL;
}

/* Returns positive on a conflicting neighbor, negative on an I/O error.
 * The real implementation is bound to the AP and only checks a proposed IP. */
static int occupied(const struct server *, uint32_t, const uint8_t *);

static struct lease *offer(struct server *s, const struct request *r, uint64_t now)
{
	/* Preserve the old MAC-based first choice (32-bit wraparound). */
	uint32_t seed = 0, range = s->last - s->first + 1;
	for (int k = 0; k < 6; ++k) seed = seed * 65600u + r->mac[k];
	seed %= range;
	for (unsigned i = 0; i <= range; ++i) {
		uint32_t ip = i ? s->first + (seed + i - 1) % range : r->requested;
		if (!in_pool(s, ip) || find(s, NULL, ip, now)) continue;
		struct lease *l = free_slot(s, now);
		if (!l) break;
		int conflict = occupied(s, ip, r->mac);
		if (conflict < 0) break;
		memset(l, 0, sizeof(*l));
		l->ip = ip;
		l->expires = now + (conflict ? CONFLICT : HOLD);
		if (conflict) continue;
		memcpy(l->mac, r->mac, 6);
		return l;
	}
	return NULL;
}

static uint8_t *option(uint8_t *p, unsigned code, uint32_t value)
{
	p[0] = code;
	p[1] = 4;
	put32(p + 2, value);
	return p + 6;
}

/* Smallest BOOTP datagram is 300 bytes. Even a 255-byte client ID fits
 * alongside all the lab options without using overloaded fields. */
static size_t reply(const struct server *s, const struct request *r, uint8_t *out,
                    int type, uint32_t ip, uint32_t duration)
{
	memset(out, 0, REPLY_SIZE);
	out[0] = 2; out[1] = 1; out[2] = 6;
	put32(out + 4, r->xid);
	out[10] = type == NAK ? 128 : r->flags;
	if (type == ACK) put32(out + 12, r->current);
	put32(out + 16, ip);
	memcpy(out + 28, r->mac, 6);
	put32(out + 236, 0x63825363);
	out[240] = 53; out[241] = 1; out[242] = type;
	uint8_t *p = option(out + 243, 54, s->ip);
	if (r->id) {
		*p++ = 61;
		*p++ = r->idlen;
		memcpy(p, r->id, r->idlen);
		p += r->idlen;
	}
	if (type != NAK) {
		if (ip) p = option(p, 51, duration);
		p = option(p, 1, s->mask);
		p = option(p, 3, s->router);
		p = option(p, 6, s->dns);
	}
	*p++ = 255;
	return p - out < 300 ? 300 : (size_t)(p - out);
}

static size_t handle(struct server *s, const struct request *r, uint8_t *out,
                     uint64_t now, int *changed)
{
	*changed = 0;
	if (r->server && r->server != s->ip) return 0;
	struct lease *l = find(s, r->mac, 0, now);
	uint32_t duration = s->duration;
	if (r->seconds && r->seconds < duration)
		duration = r->seconds < HOLD ? HOLD : r->seconds;
	switch (r->type) {
	case DISCOVER:
		if (!l) l = offer(s, r, now);
		if (!l) return 0;
		if (l->expires < now + HOLD) l->expires = now + HOLD;
		return reply(s, r, out, OFFER, l->ip, duration);
	case REQUEST: {
		uint32_t wanted = r->requested ? r->requested : r->current;
		if (!wanted) return 0;
		if (!l || wanted != l->ip)
			return r->requested ? reply(s, r, out, NAK, 0, 0) : 0;
		l->expires = now + duration;
		if (*r->name) memcpy(l->name, r->name, sizeof(l->name));
		*changed = 1;
		return reply(s, r, out, ACK, l->ip, duration);
	}
	case DECLINE:
		if (r->server && l && l->ip == r->requested) {
			memset(l->mac, 0, 6);
			memset(l->name, 0, sizeof(l->name));
			l->expires = now + CONFLICT;
			*changed = 1;
		}
		break;
	case RELEASE:
		if (r->server && l && l->ip == r->current) {
			memset(l, 0, sizeof(*l));
			*changed = 1;
		}
		break;
	case INFORM:
		if (r->current && (r->current & s->mask) == (s->ip & s->mask))
			return reply(s, r, out, ACK, 0, 0);
	}
	return 0;
}
#endif
