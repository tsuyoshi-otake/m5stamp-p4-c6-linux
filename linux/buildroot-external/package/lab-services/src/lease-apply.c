// SPDX-License-Identifier: GPL-2.0-only
/* M3-lab IPv4 lease hook. Keep the original script for installations with
 * extra hooks, Avahi or IPv6. A stock lease needs no further processes. */
#include <arpa/inet.h>
#include <sys/syscall.h>
#include <stddef.h>
#include "watch-io.h"
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ""
#endif
#define SCRIPT ROOT "/usr/share/udhcpc/default.script"
#define RESOLV ROOT "/etc/resolv.conf"
#define STATUS ROOT "/run/status.txt"
#define LAST ROOT "/run/.last_status"
#define CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_"

static const char *iface;

static char **environment;

static const char *lookup(const char *name)
{
	size_t n = strlen(name);
	for (char **v = environment; *v; ++v)
		if (!strncmp(*v, name, n) && (*v)[n] == '=') return *v + n + 1;
	return NULL;
}

static const char *value(const char *name, const char *fallback)
{
	const char *p = lookup(name);
	return p && *p ? p : fallback;
}

/* Use getdents64 directly rather than allocating a DIR buffer. Hand off
 * to the system script whenever the installed hook set is uncertain. */
static int stock_directory(int fd)
{
	struct entry {
		uint64_t inode;
		int64_t offset;
		uint16_t len;
		unsigned char type;
		char name[];
	};
	_Alignas(struct entry) char block[1024];
	int found = 0;
	for (;;) {
		long n = syscall(SYS_getdents64, fd, block, sizeof(block));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return !n && found;
		for (long pos = 0; pos < n; ) {
			struct entry *e = (void *)(block + pos);
			size_t left = n - pos, head = offsetof(struct entry, name);
			if (left <= head || e->len <= head || e->len > left ||
			    !memchr(e->name, 0, e->len - head)) return 0;
			pos += e->len;
			if (e->name[0] == '.') continue;
			struct stat st;
			if (fstatat(fd, e->name, &st, 0)) return 0;
			if (!S_ISREG(st.st_mode) || !(st.st_mode & 0111)) continue;
			if (strcmp(e->name, "01status")) return 0;
			found = 1;
		}
	}
}

static int custom_hooks(void)
{
	if (lookup("ipv6") || !access(ROOT "/usr/sbin/avahi-autoipd", X_OK))
		return 1;
	int fd = open(SCRIPT ".d", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 1;
	int stock = stock_directory(fd);
	close(fd);
	return !stock;
}

/* Distinguish a clean EOF from I/O error or a line too long to preserve. */
static int next_line(struct reader *in, char *text, size_t cap)
{
	size_t n = 0;
	for (;;) {
		if (in->pos == in->end) {
			ssize_t got = read(in->fd, in->data, sizeof(in->data));
			if (got < 0 && errno == EINTR) continue;
			if (got < 0) return -1;
			if (!got) {
				if (!n) return 0;
				break;
			}
			in->pos = 0;
			in->end = got;
		}
		char c = in->data[in->pos++];
		if (c == '\n') break;
		if (!c || n + 1 >= cap) return -1;
		text[n++] = c;
	}
	text[n] = 0;
	return 1;
}

static int ip4(struct sockaddr *dst, const char *text)
{
	struct sockaddr_in addr = { .sin_family = AF_INET };
	if (inet_pton(AF_INET, text, &addr.sin_addr) != 1) return -1;
	memcpy(dst, &addr, sizeof(addr));
	return 0;
}

static int assign(int fd, int active)
{
	struct ifreq req = {0};
	strcpy(req.ifr_name, iface);
	if (ioctl(fd, SIOCGIFFLAGS, &req)) return -1;
	req.ifr_flags |= IFF_UP;
	if (ioctl(fd, SIOCSIFFLAGS, &req)) return -1;
	const char *ip = active ? value("ip", "") : "0.0.0.0";
	if (ip4(&req.ifr_addr, ip)) return -1;
	if (ioctl(fd, SIOCSIFADDR, &req) && (active || errno != EADDRNOTAVAIL))
		return -1;
	if (!active) return 0;
	const char *mask = value("subnet", NULL), *bc = value("broadcast", NULL);
	if (mask && (ip4(&req.ifr_netmask, mask) || ioctl(fd, SIOCSIFNETMASK, &req)))
		return -1;
	if (bc && (ip4(&req.ifr_broadaddr, bc) || ioctl(fd, SIOCSIFBRDADDR, &req)))
		return -1;
	return 0;
}

static void address(struct sockaddr *dst, uint32_t net)
{
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_addr.s_addr = net };
	memcpy(dst, &addr, sizeof(addr));
}

/* /proc/net/route prints the three network-order fields as native hex
 * integers. Leave other interfaces and directly connected subnets alone. */
static void clear_routes(int fd, int classless)
{
	struct reader in;
	if (reader_open(&in, ROOT "/proc/net/route")) return;
	char line[512];
	while (next_line(&in, line, sizeof(line)) > 0) {
		char *field[8], *save;
		int i;
		for (i = 0; i < 8; i++) {
			field[i] = strtok_r(i ? NULL : line, " \t\n", &save);
			if (!field[i]) break;
		}
		if (i < 8 || strcmp(field[0], iface)) continue;
		uint32_t dst = strtoul(field[1], NULL, 16);
		uint32_t gw = strtoul(field[2], NULL, 16);
		uint32_t mask = strtoul(field[7], NULL, 16);
		if (!gw || (!classless && (dst || mask))) continue;
		struct rtentry rt = { .rt_dev = (char *)iface, .rt_flags = RTF_UP | RTF_GATEWAY };
		address(&rt.rt_dst, dst);
		address(&rt.rt_gateway, gw);
		address(&rt.rt_genmask, mask);
		if (mask == 0xffffffffU) rt.rt_flags |= RTF_HOST;
		ioctl(fd, SIOCDELRT, &rt);
	}
	reader_close(&in);
}

static int routes(int fd)
{
	/* RFC 3442: option 121 supersedes option 3, including its default. */
	const char *list = value("staticroutes", NULL);
	int classless = list != NULL;
	if (!list) list = value("router", NULL);
	if (!list) return 0;
	char copy[2048], *save, *word;
	if (strlen(list) >= sizeof(copy)) return -1;
	strcpy(copy, list);
	int rc = 0, metric = 1;
	clear_routes(fd, classless);
	for (word = strtok_r(copy, " \t", &save); word; word = strtok_r(NULL, " \t", &save)) {
		struct rtentry rt = { .rt_dev = (char *)iface, .rt_flags = RTF_UP };
		if (classless) {
			char *bits = strchr(word, '/'), *end;
			if (!bits) { rc = -1; break; }
			*bits++ = 0;
			unsigned long n = strtoul(bits, &end, 10);
			if (!*bits || *end || n > 32 || ip4(&rt.rt_dst, word)) { rc = -1; break; }
			address(&rt.rt_genmask, n ? htonl(0xffffffffU << (32 - n)) : 0);
			if (n == 32) rt.rt_flags |= RTF_HOST;
			word = strtok_r(NULL, " \t", &save);
		} else {
			address(&rt.rt_dst, 0);
			address(&rt.rt_genmask, 0);
			rt.rt_metric = metric++;
		}
		if (!word || ip4(&rt.rt_gateway, word)) { rc = -1; break; }
		if (strcmp(word, "0.0.0.0")) rt.rt_flags |= RTF_GATEWAY;
		if (ioctl(fd, SIOCADDRT, &rt) && errno != EEXIST) rc = -1;
	}
	return rc;
}

/* Stage beside the target. In the lab /etc/resolv.conf is a read-only
 * symlink into /tmp. Replace its target, never the symlink itself. */
static int stage(const char *path, char *tmp, size_t size)
{
	int n = format_text(tmp, size, "%s.tmp.%ld", path, (long)getpid());
	if (n < 0 || (size_t)n >= size) return -1;
	return open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
}

static int publish(int out, const char *tmp, const char *path, int bad)
{
	if (fchmod(out, 0644)) bad = 1;
	if (close(out) || bad || rename(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int dns_line(int out, const char *type, const char *val)
{
	char line[1024];
	int n = format_text(line, sizeof(line), "%s %s # %s\n", type, val, iface);
	return n < 0 || n >= (int)sizeof(line) || write_all(out, line);
}

static int resolver(int active)
{
	char target[64];
	ssize_t len = readlink(RESOLV, target, sizeof(target)-1);
	const char *path = RESOLV;
	if (len >= 0) {
		target[len] = 0;
		if (strcmp(target, "../tmp/resolv.conf") && strcmp(target, "/tmp/resolv.conf"))
			return -1;
		path = ROOT "/tmp/resolv.conf";
	}
	char tmp[512];
	int out = stage(path, tmp, sizeof(tmp));
	if (out < 0) return -1;
	struct reader in;
	int bad = 0;
	if (reader_open(&in, path)) bad = errno != ENOENT;
	else {
		char line[1024], suffix[IFNAMSIZ + 3];
		format_text(suffix, sizeof(suffix), "# %s", iface);
		size_t n = strlen(suffix);
		int rc;
		while ((rc = next_line(&in, line, sizeof(line))) > 0) {
			size_t count = strlen(line);
			if (count < n || strcmp(line + count - n, suffix))
				bad |= write_all(out, line) || write_all(out, "\n");
		}
		if (rc < 0) bad = 1;
		reader_close(&in);
	}
	if (active) {
		const char *search = value("search", value("domain", ""));
		if (*search && !search[strspn(search, CHARS " ")])
			bad |= dns_line(out, "search", search);
		char copy[1024], *save;
		const char *dns = value("dns", "");
		if (strlen(dns) >= sizeof(copy)) bad = 1;
		else {
			strcpy(copy, dns);
			for (char *p = strtok_r(copy, " \t", &save); p; p = strtok_r(NULL, " \t", &save)) {
				struct in_addr addr;
				if (inet_pton(AF_INET, p, &addr) == 1)
					bad |= dns_line(out, "nameserver", p);
			}
		}
	}
	return publish(out, tmp, path, bad);
}

static void line_value(const char *path, char *text, size_t cap)
{
	struct reader in;
	char buf[512];
	if (reader_open(&in, path)) return;
	if (next_line(&in, buf, sizeof(buf)) > 0) {
		buf[strcspn(buf, "\r")] = 0;
		if (strlen(buf) < cap) strcpy(text, buf);
	}
	reader_close(&in);
}

static void read_ssid(const char *conf, char *ssid, size_t cap)
{
	struct reader in;
	if (reader_open(&in, conf)) return;
	char line[512];
	while (next_line(&in, line, sizeof(line)) > 0) {
		char *p = line + strspn(line, " \t");
		if (strncmp(p, "ssid=", 5)) continue;
		p += 5;
		if (*p == '"') {
			char *last = strrchr(++p, '"');
			if (!last) break;
			*last = 0;
		} else p[strcspn(p, " \t\r\n")] = 0;
		if (*p && strlen(p) < cap) strcpy(ssid, p);
		break;
	}
	reader_close(&in);
}

/* Keep the existing status reader contract and change checkpoint. */
static int status(int active)
{
	const char *state = active ? "CONNECTED" : "DISCONNECTED";
	const char *ip = active ? value("ip", "none") : "none";
	const char *mask = active ? value("subnet", "none") : "none";
	const char *gw = active ? value("router", "none") : "none";
	char ssid[128] = "none", mac[32] = "unknown", wake[64] = "unknown";
	char used[32] = "unknown", largest[32] = "unknown", fails[32] = "unknown";
	char uptime[80] = "0", reason[256] = "kernel could not read the boot image";
	if (active) {
		char file[256] = "", path[512];
		line_value(ROOT "/run/.es-wpa-conf", file, sizeof(file));
		if (*file == '/' && format_text(path, sizeof(path), "%s%s", ROOT, file) < (int)sizeof(path))
			read_ssid(path, ssid, sizeof(ssid));
	}
	if (!strcmp(ssid, "none")) read_ssid(ROOT "/tmp/wpa_supplicant.conf", ssid, sizeof(ssid));
	line_value(ROOT "/sys/class/net/wlan0/address", mac, sizeof(mac));
	line_value(ROOT "/sys/kernel/board/wake_reason", wake, sizeof(wake));
	line_value(ROOT "/proc/uptime", uptime, sizeof(uptime));
	uptime[strcspn(uptime, " .")] = 0;
	struct reader pool;
	if (!reader_open(&pool, ROOT "/sys/kernel/board/nommu_pool")) {
		char line[128];
		while (next_line(&pool, line, sizeof(line)) > 0) {
			char *v = strchr(line, ' ');
			if (!v) continue;
			*v++ = 0;
			v += strspn(v, " ");
			v[strcspn(v, "\r\n")] = 0;
			if (strlen(v) >= sizeof(used)) continue;
			if (!strcmp(line, "used")) strcpy(used, v);
			if (!strcmp(line, "largest_free")) strcpy(largest, v);
			if (!strcmp(line, "alloc_fail")) strcpy(fails, v);
		}
		reader_close(&pool);
	}
	char key[1408], old[1408] = "", tmp[512];
	int n = format_text(key, sizeof(key), "%s|%s|%s|%s|%s|sta|%s", state, ip, mask, gw, ssid, used);
	if (n < 0 || n >= (int)sizeof(key)) return -1;
	line_value(LAST, old, sizeof(old));
	struct stat st;
	if (!strcmp(old, key) && !stat(STATUS, &st) && st.st_size) return 0;
	int lost = !access(ROOT "/run/.boot-nosave", F_OK);
	if (lost) line_value(ROOT "/run/.boot-nosave", reason, sizeof(reason));
	int out = stage(STATUS, tmp, sizeof(tmp));
	if (out < 0) return -1;
	char text[2304];
	n = format_text(text, sizeof(text), "# Stamp-P4 Network Status\nstatus=%s\nwifi_mode=sta\nssid=%s\n"
		"ip_address=%s\nnetmask=%s\ngateway=%s\nmac_address=%s\nssh_command=%s%s\n"
		"pool_used=%s\npool_largest_free=%s\npool_alloc_fail=%s\nwake_reason=%s\n"
		"boot_save=%s%s\nupdated_at=uptime %ss\n", state, ssid, ip, mask, gw, mac,
		active ? "ssh m5@" : "", ip, used, largest, fails, wake,
		lost ? "NOT-SAVED: " : "", lost ? reason : "ok", uptime);
	if (publish(out, tmp, STATUS, n < 0 || n >= (int)sizeof(text) || write_all(out, text))) return -1;
	out = stage(LAST, tmp, sizeof(tmp));
	if (out < 0) return -1;
	if (publish(out, tmp, LAST, write_all(out, key) || write_all(out, "\n"))) return -1;
	format_text(text, sizeof(text), "[status] Runtime status updated: status=%s ip=%s\n", state, ip);
	write_all(STDOUT_FILENO, text);
	return 0;
}

int main(int argc, char **argv, char **envp)
{
	environment = envp;
	if (argc != 2 || !*argv[1]) return 1;
	iface = value("interface", "");
	if (!*iface || strlen(iface) >= IFNAMSIZ || iface[strspn(iface, CHARS)]) return 1;
	if (custom_hooks()) {
		char *args[] = { SCRIPT, argv[1], NULL };
		execve(SCRIPT, args, envp);
		return 1;
	}
	umask(022);
	int active = !strcmp(argv[1], "bound") || !strcmp(argv[1], "renew");
	if (!active && strcmp(argv[1], "deconfig")) {
		if (!strcmp(argv[1], "leasefail") && status(0)) write_all(STDERR_FILENO, "lease-apply: status failed\n");
		return 0;
	}
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || assign(fd, active)) { write_all(STDERR_FILENO, "lease-apply: IPv4 failed\n"); return 1; }
	/* A DNS, optional route or status error should not discard the lease. */
	if (active && routes(fd)) write_all(STDERR_FILENO, "lease-apply: routes failed\n");
	close(fd);
	if (resolver(active)) write_all(STDERR_FILENO, "lease-apply: resolver failed\n");
	if (status(active)) write_all(STDERR_FILENO, "lease-apply: status failed\n");
	return 0;
}
