/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LAB_UDHCPC_ENV_H
#define LAB_UDHCPC_ENV_H

/* Pointers to length bytes inside the receive buffer, valid for one hook. */
struct reply {
	const uint8_t *opt[122];
	unsigned type;
	uint32_t ip, server;
};

static int parse_options(struct reply *r, const uint8_t *p, size_t n)
{
	while (n) {
		unsigned tag = *p++;
		n--;
		if (!tag) continue;
		if (tag == 255) return 1;
		if (!n || *p >= n) return 0;
		size_t size = *p + 1;
		if (tag < sizeof(r->opt) / sizeof(r->opt[0]) && !r->opt[tag])
			r->opt[tag] = p;
		n -= size;
		p += size;
	}
	return 1;
}

static uint32_t option32(const struct reply *r, int tag, uint32_t fallback)
{
	const uint8_t *p = r->opt[tag];
	return p && *p == 4 ? read32(p + 1) : fallback;
}

static int parse_reply(struct reply *r, const struct client *c, const uint8_t *p, int n)
{
	*r = (struct reply){0};
	if (n < 240 || p[0] != 2 || p[1] != 1 || p[2] != 6 ||
	    read32(p + 4) != c->xid || memcmp(p + 28, c->mac, 6) ||
	    read32(p + 236) != DHCP_MAGIC || !parse_options(r, p + 240, n - 240)) return 0;
	const uint8_t *over = r->opt[52];
	if (over && (*over != 1 || (over[1] & ~3) ||
	    ((over[1] & 1) && !parse_options(r, p + 108, 128)) ||
	    ((over[1] & 2) && !parse_options(r, p + 44, 64)))) return 0;
	if (!r->opt[53] || *r->opt[53] != 1) return 0;
	r->type = r->opt[53][1];
	r->ip = read32(p + 16);
	r->server = option32(r, 54, 0);
	return r->server && r->server < 0xe0000000U && r->ip < 0xe0000000U;
}

struct environment {
	char *vars[20];
	char data[4608];
	size_t pos, count;
};

static void add(struct environment *e, const char *name, const char *value)
{
	if (!*value || e->count + 1 >= sizeof(e->vars)/sizeof(e->vars[0])) return;
	char *s = e->data + e->pos;
	size_t space = sizeof(e->data) - e->pos;
	size_t n = format_text(s, space, "%s=%s", name, value);
	if (n >= space) return;
	e->pos += n + 1;
	e->vars[e->count++] = s;
	e->vars[e->count] = NULL;
}

static void addr_text(char *s, uint32_t ip)
{
	format_text(s, 16, "%d.%d.%d.%d", (int)(ip >> 24), (int)(ip >> 16 & 255),
		    (int)(ip >> 8 & 255), (int)(ip & 255));
}

static void add_ip(struct environment *e, const char *name, uint32_t ip)
{
	char text[16];
	addr_text(text, ip);
	add(e, name, text);
}

static void add_number(struct environment *e, const char *name, uint32_t val)
{
	char text[12];
	format_text(text, sizeof(text), "%lu", (unsigned long)val);
	add(e, name, text);
}

static void ip_list(struct environment *e, const char *key, const uint8_t *opt)
{
	if (!opt || !*opt || *opt % 4) return;
	char text[1024], *out = text;
	for (unsigned i = 0; i < *opt; i += 4) {
		if (i) *out++ = ' ';
		addr_text(out, read32(opt + 1 + i));
		out += strlen(out);
	}
	add(e, key, text);
}

/* RFC 3442 option 121. Reject a malformed list as a whole so its partial
 * output cannot suppress the ordinary router option in default.script. */
static void routes(struct environment *e, const uint8_t *opt)
{
	if (!opt || !*opt) return;
	char text[1536];
	size_t used = 0;
	for (unsigned i = 1; i <= *opt;) {
		unsigned bits = opt[i++], bytes = (bits + 7) / 8;
		if (bits > 32 || i + bytes + 3 > *opt) return;
		uint8_t block[4] = {0};
		memcpy(block, opt + i, bytes);
		i += bytes;
		if (bits & 7) block[bytes - 1] &= 255 << (8 - (bits & 7));
		char net[16], via[16];
		addr_text(net, read32(block));
		addr_text(via, read32(opt + i));
		i += 4;
		used += format_text(text + used, sizeof(text) - used, "%s%s/%d %s",
				    used ? " " : "", net, (int)bits, via);
		if (used >= sizeof(text)) return;
	}
	add(e, "staticroutes", text);
}

static int host_char(unsigned c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '-' || c == '_';
}

static void domains(struct environment *e, const struct reply *r)
{
	const uint8_t *domain = r->opt[15];
	char text[512];
	if (domain && *domain && domain[1] != '-') {
		unsigned i = 0;
		while (i < *domain && (domain[i + 1] == '.' || host_char(domain[i + 1]))) i++;
		if (i == *domain) {
			memcpy(text, domain + 1, i);
			text[i] = 0;
			add(e, "domain", text);
		}
	}
	/* RFC 3397 compression offsets refer to the option body. Jumps
	 * must point backwards and every expanded name has a work limit. */
	const uint8_t *p = r->opt[119];
	if (!p || !*p) return;
	unsigned n = *p++, out = 0;
	for (unsigned start = 0; start < n;) {
		unsigned pos = start, next = 0, budget = n, name = out;
		for (;;) {
			if (!budget-- || pos >= n) return;
			unsigned len = p[pos++];
			if (!len) break;
			if (len >= 192) {
				if (pos >= n) return;
				unsigned target = ((len & 63) << 8) | p[pos++];
				if (target >= pos - 2) return;
				if (!next) next = pos;
				pos = target;
				continue;
			}
			if (len > 63 || pos + len > n || out + len + 1 >= sizeof(text) ||
			    p[pos] == '-') return;
			if (out) { text[out] = out == name ? ' ' : '.'; ++out; }
			while (len--) {
				if (!host_char(p[pos])) return;
				text[out++] = p[pos++];
			}
		}
		if (out == name) return;
		start = next ? next : pos;
	}
	text[out] = 0;
	add(e, "search", text);
}

static void hook_env(struct environment *e, const struct client *c, const struct reply *r)
{
	e->pos = e->count = 0;
	add(e, "PATH", "/sbin:/usr/sbin:/bin:/usr/bin");
	add(e, "HOME", "/");
	add(e, "interface", c->name);
	if (!r) return;
	add_ip(e, "serverid", r->server);
	if (r->type != ACK) return;
	add_ip(e, "ip", c->lease.ip);
	add_number(e, "lease", option32(r, 51, 3600));
	if (r->opt[1] && *r->opt[1] == 4) {
		uint32_t mask = option32(r, 1, 0);
		if (!(~mask & (1U + ~mask))) {
			add_ip(e, "subnet", mask);
			unsigned bits = 0;
			for (; mask; mask <<= 1) ++bits;
			add_number(e, "mask", bits);
		}
	}
	if (r->opt[28] && *r->opt[28] == 4) add_ip(e, "broadcast", option32(r, 28, 0));
	ip_list(e, "router", r->opt[3]);
	ip_list(e, "dns", r->opt[6]);
	routes(e, r->opt[121]);
	domains(e, r);
}
#endif
