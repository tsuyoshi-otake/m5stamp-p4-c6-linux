// SPDX-License-Identifier: GPL-2.0-only
/* M3-lab DHCPv4 service. The AP owns one small IPv4 pool and starts
 * this program under respawn. No relay, static host database or hooks. */
#include "watch-io.h"
#include "udhcpd-lease.h"
#include <linux/if_ether.h>
#include <net/if_arp.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>

static volatile sig_atomic_t stop, flush;
static sigset_t saved;
static int use_log;

static void report(const char *msg)
{
	if (use_log) {
		const struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = "/dev/log" };
		int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (fd >= 0) {
			sendto(fd, msg, strlen(msg), MSG_NOSIGNAL,
			       (const struct sockaddr *)&addr, sizeof(addr));
			close(fd);
		}
	}
	write_all(2, msg + 4);
	write_all(2, "\n");
}
#define LOG(msg) report("<30>udhcpd: " msg)
#define ERROR(msg) report("<27>udhcpd: " msg)

static uint64_t seconds(clockid_t clock)
{
	struct timespec ts;
	if (clock_gettime(clock, &ts)) _exit(1);
	return ts.tv_sec;
}

static int number(const char **text, unsigned max)
{
	const char *p = *text;
	if (*p < '0' || *p > '9') return -1;
	unsigned n = 0;
	do {
		n = n * 10 + (*p++ - '0');
		if (n > max) return -1;
	} while (*p >= '0' && *p <= '9');
	*text = p;
	return n;
}

static int address(const char *value, uint32_t *ip)
{
	uint32_t n = 0;
	for (int i = 0; i < 4; i++) {
		int octet = number(&value, 255);
		if (octet < 0 || (i != 3 && *value++ != '.')) return -1;
		n = (n << 8) | octet;
	}
	if (*value) return -1;
	*ip = n;
	return 0;
}

static int setting(struct server *s, char *line)
{
	char *p;
	const char *delim = " \t\r\n";
	line[strcspn(line, "#")] = 0;
	const char *key = strtok_r(line, delim, &p);
	if (!key) return 0;
	int option = !strcmp(key, "opt") || !strcmp(key, "option");
	if (option) key = strtok_r(NULL, delim, &p);
	const char *val = strtok_r(NULL, delim, &p);
	if (!key || !val || strtok_r(NULL, delim, &p)) return -1;
	if (option) {
		if (!strcmp(key, "subnet")) return address(val, &s->mask);
		if (!strcmp(key, "router")) return address(val, &s->router);
		if (!strcmp(key, "dns")) return address(val, &s->dns);
		if (strcmp(key, "lease")) return -1;
		int n = number(&val, 604800);
		if (*val || n < HOLD) return -1;
		s->duration = n;
	} else if (!strcmp(key, "interface")) {
		if (strlen(val) >= sizeof(s->iface)) return -1;
		strcpy(s->iface, val);
	} else if (!strcmp(key, "lease_file") || !strcmp(key, "pidfile")) {
		if (val[0] != '/' || strlen(val) >= sizeof(s->file)) return -1;
		strcpy(*key == 'p' ? s->pidfile : s->file, val);
	} else if (!strcmp(key, "start")) return address(val, &s->first);
	else if (!strcmp(key, "end")) return address(val, &s->last);
	else if (!strcmp(key, "max_leases")) {
		int n = number(&val, MAX_LEASES);
		if (*val || n < 1) return -1;
		s->limit = n;
	} else return -1;
	return 0;
}

static int configure(struct server *s, const char *file)
{
	struct reader input;
	char line[320];
	memset(s, 0, sizeof(*s));
	s->duration = 3600;
	s->limit = MAX_LEASES;
	strcpy(s->file, "/run/udhcpd.leases");
	strcpy(s->pidfile, "/run/udhcpd.pid");
	if (reader_open(&input, file)) return -1;
	int bad = 0;
	for (;;) {
		errno = 0;
		if (!reader_line(line, sizeof(line), &input)) { bad = errno != 0; break; }
		if (strlen(line) == sizeof(line)-1 || setting(s, line)) { bad = 1; break; }
	}
	reader_close(&input);
	if (bad || !*s->iface || !s->first || s->first > s->last ||
	    !s->router || !s->dns || !strcmp(s->file, s->pidfile) ||
	    (s->mask != 0xffffff00u && s->mask != 0xffffffe0u)) return -1;
	uint32_t base = s->router & s->mask;
	return s->first > base && s->last < (base | ~s->mask) ? 0 : -1;
}

/* BusyBox lease format: 64-bit UTC save time, then 36-byte records with
 * remaining seconds and IPv4 in network order. Never use wall time for
 * a running lease, because NTP may correct the clock after first boot. */
static void save(const struct server *s, uint64_t now, uint64_t utc)
{
	uint8_t bytes[8 + MAX_LEASES * 36] = {0};
	put32(bytes, utc >> 32);
	put32(bytes + 4, utc);
	size_t n = 8;
	for (unsigned i = 0; i < s->limit; ++i) {
		const struct lease *l = s->leases + i;
		if (l->expires <= now) continue;
		put32(bytes + n, l->expires - now);
		put32(bytes + n + 4, l->ip);
		memcpy(bytes + n + 8, l->mac, 6);
		memcpy(bytes + n + 14, l->name, 20);
		n += 36;
	}
	char path[sizeof(s->file) + 6];
	format_text(path, sizeof(path), "%s.new", s->file);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd >= 0) {
		ssize_t k = write(fd, bytes, n);
		if (!close(fd) && k == (ssize_t)n && !rename(path, s->file)) return;
		unlink(path);
	}
	ERROR("cannot save leases");
}

static void restore(struct server *s, uint64_t now, uint64_t utc)
{
	uint8_t data[8 + MAX_LEASES * 36 + 1];
	int fd = open(s->file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t size = read(fd, data, sizeof(data));
	close(fd);
	if (size < 8 || (size - 8) % 36) return;
	uint64_t written = ((uint64_t)get32(data) << 32) | get32(data + 4);
	uint64_t age = utc > written ? utc - written : 0;
	for (int n = 8; n < size; n += 36) {
		uint32_t ttl = get32(data + n), ip = get32(data + n + 4);
		uint8_t *mac = data + n + 8;
		if (age >= ttl || ttl > 604800 || !in_pool(s, ip) || (mac[0] & 1) ||
		    find(s, zero_mac(mac) ? NULL : mac, ip, now)) continue;
		struct lease *l = free_slot(s, now);
		if (!l) break;
		l->ip = ip;
		l->expires = now + ttl - age;
		memcpy(l->mac, mac, 6);
		memcpy(l->name, data + n + 14, 19);
		l->name[19] = 0;
	}
}

static int open_server(struct server *s)
{
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	struct ifreq info = {0};
	strcpy(info.ifr_name, s->iface);
	if (ioctl(fd, SIOCGIFADDR, &info)) goto fail;
	s->ip = ntohl(((struct sockaddr_in *)&info.ifr_addr)->sin_addr.s_addr);
	if ((s->ip & s->mask) != (s->router & s->mask)) goto fail;
	if (ioctl(fd, SIOCGIFINDEX, &info)) goto fail;
	s->index = info.ifr_ifindex;
	if (ioctl(fd, SIOCGIFHWADDR, &info)) goto fail;
	memcpy(s->mac, info.ifr_hwaddr.sa_data, 6);
	if (ioctl(fd, SIOCGIFFLAGS, &info)) goto fail;
	s->arp = !(info.ifr_flags & (IFF_NOARP | IFF_LOOPBACK));
	int yes = 1;
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(67) };
	if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, s->iface, strlen(s->iface)+1) ||
	    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes)) ||
	    bind(fd, (struct sockaddr *)&addr, sizeof(addr))) goto fail;
	return fd;
fail:
	close(fd);
	return -1;
}

static int send_link(const struct server *s, int fd, unsigned proto,
                     const uint8_t *mac, const uint8_t *payload, size_t len)
{
	struct sockaddr_ll to = { .sll_family = AF_PACKET, .sll_ifindex = s->index,
		.sll_protocol = htons(proto), .sll_halen = 6 };
	memcpy(to.sll_addr, mac, 6);
	return sendto(fd, payload, len, 0, (struct sockaddr *)&to, sizeof(to)) ==
	       (ssize_t)len ? 0 : -1;
}

/* Only check the proposed address on the configured SoftAP. A reply
 * from this same client does not disqualify its old address. */
static int occupied(const struct server *s, uint32_t ip, const uint8_t *client)
{
	if (!s->arp) return 0;
	int fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, htons(ETH_P_ARP));
	if (fd < 0) return -1;
	struct sockaddr_ll src = { .sll_family = AF_PACKET, .sll_ifindex = s->index,
		.sll_protocol = htons(ETH_P_ARP) };
	uint8_t msg[28] = {0, 1, 8, 0, 6, 4, 0, ARPOP_REQUEST};
	memcpy(msg + 8, s->mac, 6);
	put32(msg + 14, s->ip);
	put32(msg + 24, ip);
	static const uint8_t broadcast[6] = {255,255,255,255,255,255};
	int result = -1;
	if (bind(fd, (struct sockaddr *)&src, sizeof(src)) ||
	    send_link(s, fd, ETH_P_ARP, broadcast, msg, sizeof(msg))) goto done;
	struct timespec until, left;
	if (clock_gettime(CLOCK_MONOTONIC, &until)) goto done;
	until.tv_sec += 2;
	struct pollfd watch = { .fd = fd, .events = POLLIN };
	for (;;) {
		if (clock_gettime(CLOCK_MONOTONIC, &left)) break;
		left.tv_sec = until.tv_sec - left.tv_sec;
		left.tv_nsec = until.tv_nsec - left.tv_nsec;
		if (left.tv_nsec < 0) { left.tv_sec--; left.tv_nsec += 1000000000; }
		if (left.tv_sec < 0) { result = 0; break; }
		int rc = ppoll(&watch, 1, &left, &saved);
		if (!rc) { result = 0; break; }
		if (rc < 0) {
			if (errno == EINTR && !stop) continue;
			break;
		}
		ssize_t n = recv(fd, msg, sizeof(msg), 0);
		if (n < 0 && errno != EAGAIN && errno != EINTR) break;
		if (n == 28 && !memcmp(msg, "\0\1\10\0\6\4\0\2", 8) &&
		    get32(msg + 14) == ip && memcmp(msg + 8, client, 6)) {
			result = 1;
			break;
		}
	}
done:
	close(fd);
	return result;
}

/* The link-local DHCP path must work without a default IPv4 route.
 * Address the broadcast or pre-configuration client directly on the AP.
 * Configured unicast renewals can use the regular UDP socket. */
static int send_reply(const struct server *s, int fd, const struct request *r,
                      const uint8_t *reply, size_t n)
{
	if (r->current && !reply[10]) {
		struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(68),
			.sin_addr.s_addr = htonl(r->current) };
		return sendto(fd, reply, n, 0, (struct sockaddr *)&addr, sizeof(addr)) ==
		       (ssize_t)n ? 0 : -1;
	}
	uint8_t pkt[28 + REPLY_SIZE] = {0x45};
	pkt[2] = (n+28) >> 8; pkt[3] = n+28;
	pkt[8] = 64; pkt[9] = IPPROTO_UDP;
	put32(pkt + 12, s->ip);
	put32(pkt + 16, reply[10] ? INADDR_BROADCAST : get32(reply + 16));
	unsigned sum = 0;
	for (int i = 0; i < 20; i += 2) sum += (pkt[i] << 8) + pkt[i+1];
	while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
	pkt[10] = ~sum >> 8; pkt[11] = ~sum;
	pkt[21] = 67; pkt[23] = 68;
	pkt[24] = (n+8) >> 8; pkt[25] = n+8;
	memcpy(pkt + 28, reply, n);
	/* UDP checksum across IPv4 pseudo-header, UDP header and payload. */
	sum = IPPROTO_UDP + n + 8;
	for (size_t i = 12; i < n + 28; i += 2)
		sum += (pkt[i] << 8) + (i + 1 < n + 28 ? pkt[i+1] : 0);
	while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
	if (sum == 65535) sum = 0;
	pkt[26] = ~sum >> 8; pkt[27] = ~sum;
	static const uint8_t broadcast[6] = {255,255,255,255,255,255};
	int link = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (link < 0) return -1;
	int rc = send_link(s, link, ETH_P_IP, reply[10] ? broadcast : r->mac, pkt, n + 28);
	close(link);
	return rc;
}

static void event(int sig)
{
	if (sig == SIGUSR1) flush = 1;
	else stop = 1;
}

static const char *ready_path;

static void ready_notify(void)
{
	struct sockaddr_un dest = { .sun_family = AF_UNIX };
	if (!ready_path || strncmp(ready_path, "/run/.ap-ready.", 15) ||
	    strchr(ready_path + 15, '/') || strlen(ready_path) >= sizeof(dest.sun_path))
		return;
	strcpy(dest.sun_path, ready_path);
	int sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (sock >= 0) {
		pid_t pid = getpid();
		sendto(sock, &pid, sizeof(pid), MSG_NOSIGNAL, (struct sockaddr *)&dest, sizeof(dest));
		close(sock);
	}
}

static int serve(struct server *s, int fd)
{
	struct pollfd watch = { .fd = fd, .events = POLLIN };
	uint8_t input[1500], out[REPLY_SIZE];
	restore(s, seconds(CLOCK_MONOTONIC), seconds(CLOCK_REALTIME));
	ready_notify();
	while (!stop) {
		if (flush) {
			flush = 0;
			save(s, seconds(CLOCK_MONOTONIC), seconds(CLOCK_REALTIME));
		}
		int rc = ppoll(&watch, 1, NULL, &saved);
		if (rc < 0 && errno == EINTR) continue;
		if (rc < 0) return 1;
		struct sockaddr_in src;
		socklen_t len = sizeof(src);
		ssize_t n = recvfrom(fd, input, sizeof(input), MSG_TRUNC,
		                     (struct sockaddr *)&src, &len);
		if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
		if (n < 0) return 1;
		struct request r;
		if (src.sin_port != htons(68) || n > (ssize_t)sizeof(input) ||
		    decode(&r, input, n)) continue;
		int changed;
		size_t count = handle(s, &r, out, seconds(CLOCK_MONOTONIC), &changed);
		if (count && send_reply(s, fd, &r, out, count)) ERROR("cannot send reply");
		if (changed) save(s, seconds(CLOCK_MONOTONIC), seconds(CLOCK_REALTIME));
	}
	save(s, seconds(CLOCK_MONOTONIC), seconds(CLOCK_REALTIME));
	return 0;
}

int main(int argc, char **argv, char **envp)
{
	int i = 1, foreground = 0;
	const char *file = "/etc/udhcpd.conf";
	for (; i < argc && *argv[i] == '-'; ++i) {
		if (!strcmp(argv[i], "-S")) use_log = 1;
		else if (!strcmp(argv[i], "-f")) foreground = 1;
		else return 2;
	}
	if (i < argc) file = argv[i++];
	if (!foreground || i != argc) return 2;
	LOG("started");
	struct server s;
	if (configure(&s, file)) { ERROR("invalid SoftAP configuration"); return 1; }
	sigset_t events;
	sigemptyset(&events);
	struct sigaction action = { .sa_handler = event };
	sigemptyset(&action.sa_mask);
	const int signals[] = {SIGTERM, SIGINT, SIGUSR1};
	for (unsigned j = 0; j < sizeof(signals)/sizeof(signals[0]); ++j) {
		sigaddset(&events, signals[j]);
		if (sigaction(signals[j], &action, NULL)) return 1;
	}
	if (sigprocmask(SIG_BLOCK, &events, &saved)) return 1;
	int fd = open_server(&s);
	if (fd < 0) { ERROR("cannot bind SoftAP"); return 1; }
	char pid[24];
	format_text(pid, sizeof(pid), "%ld\n", (long)getpid());
	if (write_text(s.pidfile, pid)) ERROR("cannot write pidfile");
	else for (; envp && *envp; ++envp)
		if (!strncmp(*envp, "M5_AP_READY=", 12))
			ready_path = *envp + 12;
	int rc = serve(&s, fd);
	unlink(s.pidfile);
	close(fd);
	return rc;
}
