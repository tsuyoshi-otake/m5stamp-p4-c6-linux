// SPDX-License-Identifier: GPL-2.0-only
/* wlan0 only. Read cached kernel state; never trigger a scan or change the link. */
#include "info.h"
#include <linux/sockios.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>

/* Linux/RISC-V socket ABI. <linux/if.h> pulls in libc's <sys/socket.h>.
 * The common ifreq union starts at offset 16; pad for 64-bit host tests. */
enum { INET = 2, NETLINK = 16, DGRAM = 2, RAW = 3, NONBLOCK = 04000,
       CLOEXEC = 02000000, TRUNC = 0x20, BROADCAST = 2 };
struct request {
	char name[16];
	union {
		int index;
		unsigned short flags;
		struct { unsigned short family; unsigned char data[14]; } addr;
		unsigned char padding[24];
	} u;
};

static void mac(const unsigned char *p, int upper)
{
	for (unsigned i = 0; i < 6; i++) {
		if (i) out(":");
		hexbyte(p[i], upper);
	}
}

static int ipv4(int fd, struct request *r, int cmd, const char *label)
{
	if (SC(__NR_ioctl, fd, cmd, r, 0, 0, 0) < 0 || r->u.addr.family != INET)
		return 0;
	out(label);
	/* sockaddr_in starts with family and port. Address bytes are network order. */
	for (unsigned i = 2; i < 6; i++) {
		if (i > 2) out(".");
		number(r->u.addr.data[i]);
	}
	return 1;
}

static unsigned interface(void)
{
	int fd = SC(__NR_socket, INET, DGRAM|NONBLOCK|CLOEXEC, 0, 0, 0, 0);
	if (fd < 0) return 0;
	struct request r = {.name = "wlan0"};
	unsigned index = 0;
	if (SC(__NR_ioctl, fd, SIOCGIFINDEX, &r, 0, 0, 0) == 0 && r.u.index > 0) {
		index = r.u.index;
		int broadcast = !SC(__NR_ioctl, fd, SIOCGIFFLAGS, &r, 0, 0, 0) &&
				(r.u.flags & BROADCAST);
		int hw = !SC(__NR_ioctl, fd, SIOCGIFHWADDR, &r, 0, 0, 0);
		if (hw) {
			out("wlan0     Link encap:Ethernet  HWaddr ");
			mac(r.u.addr.data, 1);
			out("  \n");
		}
		if (ipv4(fd, &r, SIOCGIFADDR, "          inet addr:")) {
			if (broadcast) ipv4(fd, &r, SIOCGIFBRDADDR, "  Bcast:");
			ipv4(fd, &r, SIOCGIFNETMASK, "  Mask:");
			out("\n");
		} else if (!hw) out("wlan0: not present\n");
	}
	close_fd(fd);
	return index;
}

struct span { const unsigned char *p; unsigned n; };

static struct span attr(struct span data, unsigned type)
{
	while (data.n >= sizeof(struct nlattr)) {
		struct nlattr a;
		memcpy(&a, data.p, sizeof(a));
		unsigned step = NLA_ALIGN(a.nla_len);
		if (a.nla_len < NLA_HDRLEN || step > data.n) break;
		if ((a.nla_type & NLA_TYPE_MASK) == type)
			return (struct span){data.p + NLA_HDRLEN, a.nla_len - NLA_HDRLEN};
		data.p += step;
		data.n -= step;
	}
	return (struct span){0};
}

static unsigned u32(struct span data, unsigned type, unsigned fallback)
{
	struct span v = attr(data, type);
	if (v.n == sizeof(fallback)) memcpy(&fallback, v.p, v.n);
	return fallback;
}

/* SSID elements are arbitrary bytes. Match iw's printable text and hex escapes. */
static void ssid(struct span ies)
{
	while (ies.n >= 2) {
		unsigned n = ies.p[1];
		if (n + 2 > ies.n) break;
		if (!ies.p[0]) {
			if (n > 32) break;
			out("\tSSID: ");
			for (unsigned i = 0; i < n; i++) {
				unsigned char c = ies.p[i+2];
				if ((c > ' ' && c < 127 && c != '\\') ||
				    (c == ' ' && i && i+1 < n)) emit(&c, 1);
				else { out("\\x"); hexbyte(c, 0); }
			}
			out("\n");
			break;
		}
		ies.p += n + 2;
		ies.n -= n + 2;
	}
}

static int show_link(struct span data, unsigned index)
{
	if (u32(data, NL80211_ATTR_IFINDEX, 0) != index) return 0;
	struct span bss = attr(data, NL80211_ATTR_BSS);
	struct span id = attr(bss, NL80211_BSS_BSSID);
	if (id.n != 6) return 0;
	unsigned status = u32(bss, NL80211_BSS_STATUS, ~0u);
	switch (status) {
	case NL80211_BSS_STATUS_ASSOCIATED: out("Connected to "); break;
	case NL80211_BSS_STATUS_IBSS_JOINED: out("Joined IBSS "); break;
	case NL80211_BSS_STATUS_AUTHENTICATED: out("Authenticated with "); break;
	default: return 0;
	}
	mac(id.p, 0);
	out(" (on wlan0)\n");
	if (status == NL80211_BSS_STATUS_AUTHENTICATED) {
		out("Not connected.\n");
		return 1;
	}
	ssid(attr(bss, NL80211_BSS_INFORMATION_ELEMENTS));
	unsigned freq = u32(bss, NL80211_BSS_FREQUENCY, 0);
	if (freq) {
		out("\tfreq: ");
		number(freq);
		out(".");
		number(u32(bss, NL80211_BSS_FREQUENCY_OFFSET, 0));
		out("\n");
	}
	return 1;
}

/* One attribute per request: resolve the family, then dump cached scan results. */
static int query(int fd, unsigned family, unsigned index)
{
	int scan = family != GENL_ID_CTRL;
	unsigned seq = scan ? 2 : 1;
	struct {
		struct nlmsghdr h;
		struct genlmsghdr g;
		struct nlattr a;
		char value[8];
	} req = {
		.h = {.nlmsg_type = family, .nlmsg_seq = seq,
		      .nlmsg_flags = NLM_F_REQUEST | (scan ? NLM_F_DUMP : 0)},
		.g = {.cmd = scan ? NL80211_CMD_GET_SCAN : CTRL_CMD_GETFAMILY, .version = 1},
		.a = {.nla_type = scan ? NL80211_ATTR_IFINDEX : CTRL_ATTR_FAMILY_NAME,
		      .nla_len = NLA_HDRLEN + (scan ? sizeof(index) : sizeof("nl80211"))},
		.value = "nl80211"
	};
	if (scan) memcpy(req.value, &index, sizeof(index));
	unsigned hdr = NLMSG_HDRLEN + GENL_HDRLEN;
	unsigned bytes = req.h.nlmsg_len = hdr + NLA_ALIGN(req.a.nla_len);
	struct sockaddr_nl kernel = {.nl_family = NETLINK};
	if (SC(__NR_sendto, fd, &req, bytes, 0, &kernel, sizeof(kernel)) != (long)bytes) return 0;

	/* No waits on missing modules or incomplete dumps; cap the work even on
	 * busy channels. Only a complete, successful dump proves disconnection. */
	for (unsigned i = 0; i < 32; i++) {
		struct sockaddr_nl peer = {0};
		unsigned size = sizeof(peer);
		long got = SC(__NR_recvfrom, fd, scratch, sizeof(scratch), TRUNC, &peer, &size);
		if (got <= 0 || (size_t)got > sizeof(scratch) || size != sizeof(peer) ||
		    peer.nl_family != NETLINK || peer.nl_pid || peer.nl_groups) break;
		for (unsigned pos = 0; pos < (unsigned)got; ) {
			struct nlmsghdr h;
			if (sizeof(h) > (unsigned)got - pos) return 0;
			memcpy(&h, scratch + pos, sizeof(h));
			if (h.nlmsg_len < sizeof(h) || h.nlmsg_len > (unsigned)got - pos ||
			    h.nlmsg_seq != seq || (h.nlmsg_flags & NLM_F_DUMP_INTR)) return 0;
			const unsigned char *p = scratch + pos;
			if (scan && h.nlmsg_type == NLMSG_DONE) {
				int err = 0;
				if (h.nlmsg_len >= NLMSG_LENGTH(sizeof(err)))
					memcpy(&err, p + NLMSG_HDRLEN, sizeof(err));
				else if (h.nlmsg_len != NLMSG_HDRLEN) return 0;
				if (!err) out("Not connected.\n");
				return 0;
			}
			if (h.nlmsg_type != family || h.nlmsg_len < hdr) return 0;
			struct span data = {p + hdr, h.nlmsg_len - hdr};
			if (!scan) {
				if (p[NLMSG_HDRLEN] != CTRL_CMD_NEWFAMILY) return 0;
				struct span id = attr(data, CTRL_ATTR_FAMILY_ID);
				uint16_t value;
				if (id.n != sizeof(value)) return 0;
				memcpy(&value, id.p, sizeof(value));
				return value >= GENL_START_ALLOC ? value : 0;
			}
			if (p[NLMSG_HDRLEN] == NL80211_CMD_NEW_SCAN_RESULTS &&
			    show_link(data, index)) return 0;
			pos += NLMSG_ALIGN(h.nlmsg_len);
		}
	}
	return 0;
}

void wifi(void)
{
	unsigned index = 0;
	if (!dir_ok(P("/sys/class/net")) || available(P("/sys/class/net/wlan0"), 0))
		index = interface();
	if (!index) {
		out("wlan0: not present\n");
		return;
	}
	int fd = SC(__NR_socket, NETLINK, RAW|NONBLOCK|CLOEXEC, NETLINK_GENERIC, 0, 0, 0);
	if (fd < 0) return;
	int family = query(fd, GENL_ID_CTRL, index);
	if (family) query(fd, family, index);
	close_fd(fd);
}
