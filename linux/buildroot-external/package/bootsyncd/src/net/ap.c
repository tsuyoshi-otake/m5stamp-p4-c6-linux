// SPDX-License-Identifier: GPL-2.0-only
/* AP activation, observed SDIO liveness and late DHCP status repair. */
#include "wifi.h"
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>

#define AP_IP "192.168.4.1"
#define MASK_24 "255.255.255.0"
#define MASK_27 "255.255.255.224"
#define DHCP_24 ROOT "/etc/udhcpd.conf"
#define DHCP_27 RUN "udhcpd-27.conf"

struct subnet {
	const char *mask;
	const char *file;
};

static int prepare_27(void)
{
	char line[512], output[4096];
	size_t used = 0;
	int changed = 0, rc = -1;
	FILE *f = fopen(DHCP_24, "r");
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		if (!strchr(line, '\n') && !feof(f))
			goto done;
		const char *s = line;
		if (!strncmp(s, "opt subnet ", 11)) {
			s = "opt subnet " MASK_27 "\n";
			changed++;
		}
		size_t n = strlen(s);
		if (n >= sizeof(output) - used)
			goto done;
		memcpy(output + used, s, n);
		used += n;
	}
	output[used] = 0;
	if (!ferror(f) && changed == 1)
		rc = put_file(DHCP_27, output);
done:
	fclose(f);
	return rc;
}

/* Never advertise a prefix different from the interface's own address. */
static struct subnet ap_subnet(void)
{
	char prefix[32];
	if (!setting(select_cfg(), "wifi_ap_prefix", prefix, sizeof(prefix)) &&
	    *prefix && strcmp(prefix, "24")) {
		if (strcmp(prefix, "27"))
			note("M3-lab: CONFIG ERROR: wifi_ap_prefix must be 24 or 27, using /24");
		else if (!prepare_27())
			return (struct subnet){ MASK_27, DHCP_27 };
		else
			note("M3-lab: cannot prepare SoftAP /27 DHCP configuration, using /24");
	}
	return (struct subnet){ MASK_24, DHCP_24 };
}

static int dhcp_ready(void)
{
	if (!process("udhcpd", 0))
		return 0;
	FILE *f = fopen(ROOT "/proc/net/udp", "r");
	if (!f)
		return 0;
	char line[512];
	int found = 0;
	while (fgets(line, sizeof(line), f)) {
		char *save;
		if (!strtok_r(line, " \t", &save))
			continue;
		char *local = strtok_r(NULL, " \t\n", &save);
		const char *port = local ? strchr(local, ':') : NULL;
		if (port && !strcmp(port, ":0043")) {
			found = 1;
			break;
		}
	}
	fclose(f);
	return found;
}

static void inspect_mode(const char *line, void *arg)
{
	const char *s = strchr(line, '*');
	if (!s || (s[1] != ' ' && s[1] != '\t'))
		return;
	s++;
	s += strspn(s, " \t");
	if (!strncmp(s, "AP", 2) && strchr(" \t/", s[2]))
		*(int *)arg = 1;
}

static int ap_supported(void)
{
	int found = 0;
	return !stream_command((const char *const[]){IW_BIN, "phy", NULL},
			       inspect_mode, &found) && found;
}

struct ap_info {
	char type[32];
	char ssid[160];
};

static void inspect_info(const char *line, void *arg)
{
	struct ap_info *info = arg;
	line += strspn(line, " \t");
	if (!strncmp(line, "type ", 5) && strlen(line + 5) < sizeof(info->type))
		strcpy(info->type, line + 5);
	if (!strncmp(line, "ssid ", 5) && strlen(line + 5) < sizeof(info->ssid))
		strcpy(info->ssid, line + 5);
}

static int ap_info(struct ap_info *info)
{
	memset(info, 0, sizeof(*info));
	return !stream_command((const char *const[]){IW_BIN, "dev", "wlan0", "info", NULL},
			       inspect_info, info) && !strcmp(info->type, "AP") && *info->ssid;
}

struct ap_status {
	char state[32], mode[16], ip[32], mask[32], gw[32], ssid[160];
};

static int pending_ap(struct ap_status *ap)
{
	FILE *f = fopen(RUN "status.txt", "r");
	if (!f)
		return 0;
	char line[512];
	int ok = 1;
	while (fgets(line, sizeof(line), f)) {
		if (!strchr(line, '\n') && !feof(f)) {
			ok = 0;
			break;
		}
		line[strcspn(line, "\r\n")] = 0;
		char *value = strchr(line, '=');
		if (!value)
			continue;
		*value++ = 0;
#define FIELD(key, member) if (!strcmp(line, key)) { \
	if (strlen(value) >= sizeof(ap->member)) { ok = 0; break; } \
	strcpy(ap->member, value); \
}
		FIELD("status", state)
		FIELD("wifi_mode", mode)
		FIELD("ip_address", ip)
		FIELD("netmask", mask)
		FIELD("gateway", gw)
		FIELD("ssid", ssid)
#undef FIELD
	}
	ok = ok && !ferror(f);
	fclose(f);
	return ok && !strcmp(ap->state, "AP_DHCP_FAILED") && !strcmp(ap->mode, "ap");
}

/* The watcher may have queued this request behind a change of AP. */
void ap_dhcp_status(void)
{
	struct ap_status ap = {0};
	struct ap_info info;
	if (!pending_ap(&ap))
		return;
	if (!dhcp_ready()) {
		note("M3-lab: SoftAP DHCP remains unavailable; status=AP_DHCP_FAILED");
		return;
	}
	if (ap_info(&info) && !strcmp(info.ssid, ap.ssid) &&
	    !wifi_status("AP_ACTIVE", *ap.ip ? ap.ip : AP_IP, *ap.mask ? ap.mask : MASK_24,
			 *ap.gw ? ap.gw : AP_IP, ap.ssid, "ap"))
		note("M3-lab: SoftAP DHCP recovered; status=AP_ACTIVE");
}

/* Prefer a private cursor at the end of kmsg to reading the whole ring.
 * Images without /dev/kmsg retain the original dmesg line-count check. */
struct log_delta {
	int fd;
	unsigned before, seen;
	int error;
};

static int sdio_error(const char *line)
{
	return strstr(line, "Failed to send data") || strstr(line, "CMD53 read/write error");
}

static void log_line(const char *line, void *arg)
{
	struct log_delta *log = arg;
	if (++log->seen > log->before && sdio_error(line))
		log->error = 1;
}

static void log_mark(struct log_delta *log)
{
	memset(log, 0, sizeof(*log));
	log->fd = open(ROOT "/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (log->fd >= 0) {
		if (lseek(log->fd, 0, SEEK_END) >= 0)
			return;
		close(log->fd);
		log->fd = -1;
	}
	stream_command((const char *const[]){ROOT "/bin/dmesg", NULL}, log_line, log);
	log->before = log->seen;
	log->error = 0;
}

static int new_sdio_error(struct log_delta *log)
{
	if (log->fd < 0) {
		log->seen = 0;
		stream_command((const char *const[]){ROOT "/bin/dmesg", NULL}, log_line, log);
		return log->error;
	}
	for (;;) {
		char record[4096];
		ssize_t n = read(log->fd, record, sizeof(record)-1);
		if (n < 0 && (errno == EINTR || errno == EPIPE))
			continue;
		if (n <= 0)
			return 0;
		record[n] = 0;
		if (sdio_error(record))
			return 1;
	}
}

static int ap_wait(struct log_delta *log)
{
	struct ap_info info;
	for (int i = 0; i < 10; i++) {
		int ready = ap_info(&info);
		if (new_sdio_error(log)) {
			note("M3-lab: SoftAP check failed (SDIO link errors after AP start)");
			return 0;
		}
		if (ready)
			return 1;
		wait_seconds(1);
	}
	if (strcmp(info.type, "AP"))
		note("M3-lab: SoftAP check failed (wlan0 is not in AP mode, type %s)",
		     *info.type ? info.type : "unknown");
	else
		note("M3-lab: SoftAP check failed (no ssid in iw dev wlan0 info)");
	return 0;
}

static int bring_up(const char *mask)
{
	struct log_delta log;
	log_mark(&log);
	set_iface("wlan0", NULL, NULL, 0);
	if (CMD(IW_BIN, "dev", "wlan0", "set", "type", "__ap"))
		CMD(IW_BIN, "dev", "wlan0", "set", "type", "ap");
	set_iface("wlan0", AP_IP, mask, 1);
	clear_wpa();
	apply_channel();
	txpower_apply("pre");
	start_wpa();
	int ready = ap_wait(&log);
	if (log.fd >= 0)
		close(log.fd);
	return ready;
}

/* The socket belongs only to the starter. A respawned server may
 * find it gone. The UDP and process checks remain authoritative. */
static int ready_open(struct sockaddr_un *addr)
{
#if defined(NET_TEST) || defined(DHCP_FIXED_WAIT)
	(void)addr;
	return -1;
#else
	struct timespec now;
	if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
	int n = snprintf(addr->sun_path, sizeof(addr->sun_path),
			 RUN ".ap-ready.%ld.%ld", (long)getpid(), now.tv_nsec);
	if (n < 0 || (size_t)n >= sizeof(addr->sun_path)) return -1;
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	if (bind(fd, (struct sockaddr *)addr, sizeof(*addr))) {
		close(fd);
		return -1;
	}
	if (setenv("M5_AP_READY", addr->sun_path, 1)) {
		close(fd);
		unlink(addr->sun_path);
		return -1;
	}
	return fd;
#endif
}

static void ready_wait(int fd, const char *path)
{
	if (fd < 0) {
		wait_seconds(1);
		return;
	}
	struct timespec end, now;
	struct pollfd pfd = { .fd = fd, .events = POLLIN };
	if (!clock_gettime(CLOCK_MONOTONIC, &end)) {
		end.tv_sec++;
		while (!clock_gettime(CLOCK_MONOTONIC, &now)) {
			long ms = (end.tv_sec - now.tv_sec) * 1000L +
				  (end.tv_nsec - now.tv_nsec) / 1000000L;
			if (ms <= 0) break;
			int rc = poll(&pfd, 1, (int)ms);
			if (rc < 0 && errno == EINTR) continue;
			if (rc <= 0 || !(pfd.revents & POLLIN)) break;
			pid_t pid;
			char buf[32];
			if (recv(fd, &pid, sizeof(pid), MSG_TRUNC) == sizeof(pid) &&
			    pid > 1 && !read_line(RUN "udhcpd.pid", buf, sizeof(buf)) &&
			    strtol(buf, NULL, 10) == pid && dhcp_ready())
				break;
		}
	}
	close(fd);
	unlink(path);
}

static void serve_dhcp(const char *file)
{
	if (access(DHCP_SERVER, X_OK)) {
		note("M3-lab: udhcpd not found");
		return;
	}
	mkdir(ROOT "/tmp", 0755);
	mkdir(ROOT "/var/lib", 0755);
	mkdir(ROOT "/var/lib/misc", 0755);
	int fd = open(RUN "udhcpd.leases", O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	if (fd >= 0)
		close(fd);
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	int ready = ready_open(&addr);
	pid_t pid = SPAWN(RESPAWN_BIN, "--", DHCP_SERVER, "-f", "-S", file);
	if (ready >= 0) unsetenv("M5_AP_READY");
	if (save_supervisor(DHCP_SUP, pid))
		note("M3-lab: udhcpd supervisor unavailable");
	ready_wait(ready, addr.sun_path);
	if (dhcp_ready())
		note("M3-lab: udhcpd ready on wlan0 (192.168.4.1)");
	else
		note("M3-lab: udhcpd launch requested but not ready");
}

void start_ap(void)
{
	char ssid[128] = "";
	note("M3-lab: starting SoftAP mode from %s", conf);
	stop_udhcpd();
	conf_ssid(ssid, sizeof(ssid));
	if (!ap_supported()) {
		note("M3-lab: SoftAP FAILED: the wlan driver was built without AP mode");
		goto failed;
	}
	struct subnet network = ap_subnet();
	if (!bring_up(network.mask)) {
		note("M3-lab: retrying SoftAP once after C6 re-init");
		c6_reinit();
		if (!bring_up(network.mask)) {
			note("M3-lab: SoftAP FAILED: no live AP after C6 re-init");
			goto failed;
		}
	}
	txpower_apply("up");
	serve_dhcp(network.file);
	note("M3-lab: SoftAP started (SSID: %s, IP: 192.168.4.1)", *ssid ? ssid : "m5");
	ssh_restart();
	wifi_status(dhcp_ready() ? "AP_ACTIVE" : "AP_DHCP_FAILED", AP_IP, network.mask, AP_IP,
		    *ssid ? ssid : "m5", "ap");
	return;

failed:
	ssh_restart();
	wifi_status("AP_FAILED", "none", "none", "none", *ssid ? ssid : "none", "ap");
}
