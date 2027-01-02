// SPDX-License-Identifier: GPL-2.0-only
/* Run the real STA/AP state machines with a private filesystem, synthetic
 * time and deterministic process/driver events. No program or signal leaves
 * this test process. */
#include <assert.h>
#include <stdarg.h>
#include "net.h"
#ifndef NET_TEST
#error Build with NET_TEST
#endif
_Static_assert(sizeof(ROOT) > 2, "set ROOT to a private temporary directory");

static int fake_kill(pid_t, int);
static int fake_stat(const char *, struct stat *);
#define kill fake_kill
#define stat(path, st) fake_stat(path, st)
#include "wifi.c"
#include "ap.c"
#undef stat
#undef kill

#define CFG ROOT "/boot/config.txt"
#define TEST_CONF RUN "wpa_cfg.conf"
#define SSID "test AP"
#define UDP ROOT "/proc/net/udp"

const char *conf;
static struct {
	int ticks, sup, child, exit_after, signals, direct, broadcast, hup, online_at;
	int client, leases, addr, released, renewed, server, busy, native_busy, ntps, rtc, synced, ntp_rc;
	int connecting, reset, phy, info, info_at, bad_sdio, log_reads, up, pre, attempts, reject;
	int ap, countries, stale, errors, assoc, connected, ap_running;
	const char *prefix, *ntp;
	char state[64], mask[32], host[256], daemon_file[512];
} t;

static int fake_stat(const char *path, struct stat *st)
{
	if (!strcmp(path, ROOT "/dev/rtc0") && t.rtc) {
		st->st_mode = S_IFCHR;
		return 0;
	}
	return stat(path, st);
}

static int fake_kill(pid_t pid, int sig)
{
	assert(pid > 1);
	if (pid == 100 && sig == SIGTERM) {
		t.signals++;
		return t.sup ? 0 : -1;
	}
	if (pid == 200) {
		if (sig == SIGTERM) t.direct++;
		if (sig == SIGHUP) t.hup++;
		return t.child ? 0 : -1;
	}
	assert(pid == 300 && sig == SIGTERM);
	return 0;
}

int process(const char *name, int sig)
{
	if (!strcmp(name, "wpa_supplicant")) {
		if (sig) { assert(sig == SIGTERM); t.broadcast++; }
		return t.ticks < t.exit_after;
	}
	if (!strcmp(name, "udhcpd")) return t.server;
	if (!strcmp(name, "inetd")) return 1;
	if (!strcmp(name, "ntpd")) return t.busy;
	if (!strcmp(name, "ntp-once")) return t.native_busy;
	assert(!strcmp(name, "udhcpc"));
	if (sig == SIGUSR2) t.released++;
	if (sig == SIGUSR1) {
		assert(t.released == 1);
		t.renewed++;
	}
	return t.client;
}

void note(const char *fmt, ...)
{
	if (strstr(fmt, "SoftAP FAILED")) t.errors++;
	if (strstr(fmt, "association complete")) t.assoc++;
	if (strstr(fmt, "SoftAP started")) t.ap_running++;
}

int put_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;
	assert(fputs(text, f) >= 0);
	return fclose(f);
}

int read_line(const char *path, char *buf, size_t cap)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	char *ok = fgets(buf, cap, f);
	fclose(f);
	if (!ok) return -1;
	buf[strcspn(buf, "\r\n")] = 0;
	return 0;
}

int read_int(const char *path)
{
	char buf[32];
	return read_line(path, buf, sizeof(buf)) ? 0 : atoi(buf);
}

void wait_seconds(unsigned int seconds)
{
	t.ticks += seconds;
	if (t.online_at && t.ticks >= t.online_at)
		assert(!put_file(WLAN "operstate", "up\n"));
}

const char *select_cfg(void) { return CFG; }
void conf_ssid(char *buf, size_t cap) { snprintf(buf, cap, "%s", SSID); }
int select_conf(void) { return t.ap; }
void apply_channel(void) {}
int apply_country(int live) { assert(!live); t.connecting = 1; t.countries++; return 0; }
void txpower_apply(const char *phase)
{
	if (!strcmp(phase, "up")) {
		assert(t.attempts && t.pre && (t.assoc || t.info));
		t.up++;
	}
	else { assert(!strcmp(phase, "pre")); t.pre++; }
}

int setting(const char *file, const char *key, char *buf, size_t cap)
{
	assert(!strcmp(file, CFG));
	const char *s = !strcmp(key, "ntp_server") ? t.ntp : t.prefix;
	if (!s) return -1;
	return snprintf(buf, cap, "%s", s) < (int)cap ? 0 : -1;
}

int has_ip(void) { return t.addr; }
int set_iface(const char *name, const char *ip, const char *mask, int up)
{
	assert(!strcmp(name, "wlan0"));
	if (up && mask) {
		assert(!strcmp(ip, AP_IP));
		assert(!strcmp(mask, !strcmp(t.prefix, "27") ? MASK_27 : MASK_24));
	}
	return 0;
}

void clear_wpa(void) {}
int c6_reinit(void) { t.reset++; return 0; }

pid_t background(const char *const *argv)
{
	if (!strcmp(argv[0], RESPAWN_BIN)) {
		if (!strcmp(argv[1], "--")) {
			assert(!strcmp(argv[2], DHCP_SERVER) && !strcmp(argv[3], "-f"));
			assert(!strcmp(argv[4], "-S") && !argv[6]);
			strcpy(t.daemon_file, argv[5]);
			return 300;
		}
		if (t.connecting) assert(t.pre > 0);
		assert(!strcmp(argv[1], "-d") && !strcmp(argv[2], "5"));
		assert(!strcmp(argv[3], "-p") && !strcmp(argv[4], WPA_PID));
		assert(!strcmp(argv[5], "--") && !strcmp(argv[6], SUPPLICANT));
		assert(!strcmp(argv[7], "-q") && !strcmp(argv[8], "-i"));
		assert(!strcmp(argv[9], "wlan0") && !strcmp(argv[10], "-c"));
		assert(!strcmp(argv[11], conf) && !argv[12]);
		t.sup = 1;
		if (++t.attempts > t.reject) {
			assert(!put_file(WPA_PID, "200\n"));
			t.child = 1;
		}
		return 100;
	}
	if (!strcmp(argv[0], DHCP_CLIENT)) {
		assert(!strcmp(argv[1], "-f") && !strcmp(argv[3], "wlan0"));
		t.leases++;
		return 555;
	}
	if (!strcmp(argv[0], ROOT "/etc/init.d/S40network")) {
		assert(!strcmp(argv[1], "--ntp-sync") && !argv[3]);
		strcpy(t.host, argv[2]);
		t.connected++;
		return 111;
	}
#if NTP_NATIVE
	assert(!strcmp(argv[0], NTP_BIN) && !argv[2]);
	t.ntps++;
	strcpy(t.host, argv[1]);
#else
	assert(!strcmp(argv[0], NTP_BIN) && !strcmp(argv[1], "-n"));
	assert(!strcmp(argv[2], "-q") && !strcmp(argv[3], "-p") && !argv[5]);
	t.ntps++;
	strcpy(t.host, argv[4]);
#endif
	return 111;
}

int command(const char *const *argv, char *buf, size_t cap)
{
	assert(!buf && !cap);
	if (!strcmp(argv[0], STATUS_BIN)) {
		assert(!argv[7] && !strcmp(argv[5], SSID));
		strcpy(t.state, argv[1]);
		strcpy(t.mask, argv[3]);
		if (!strcmp(argv[1], "AP_ACTIVE") || !strcmp(argv[1], "AP_DHCP_FAILED")) {
			assert(!strcmp(argv[2], AP_IP) && !strcmp(argv[4], AP_IP));
			assert(!strcmp(argv[6], "ap"));
		}
	} else if (!strcmp(argv[0], NTP_BIN)) {
		assert(!strcmp(argv[NTP_NATIVE ? 1 : 4], "rtc.test"));
		return t.ntp_rc;
	} else if (!strcmp(argv[0], ROOT "/etc/init.d/S02rtc")) {
		assert(!strcmp(argv[1], "synced"));
		t.synced++;
	} else {
		assert(!strcmp(argv[0], IW_BIN) && !strcmp(argv[3], "set"));
	}
	return 0;
}

int command_pass(const char *const *argv)
{
	assert(!strcmp(argv[0], IW_BIN) && !strcmp(argv[3], "link"));
	return 0;
}

int stream_command(const char *const *argv, void (*line)(const char *, void *), void *arg)
{
	if (!strcmp(argv[0], ROOT "/bin/dmesg")) {
		line("old CMD53 read/write error", arg);
		if (t.bad_sdio && (t.log_reads++ & 1))
			line("esp32_sdio: Failed to send data", arg);
		return 0;
	}
	assert(!strcmp(argv[0], IW_BIN));
	if (!strcmp(argv[1], "phy")) {
		line("\t * AP_VLAN", arg);
		if (t.phy) line("\t * AP", arg);
	} else if (!strcmp(argv[3], "info")) {
		t.info++;
		line(t.phy ? "\ttype AP" : "\ttype managed", arg);
		if (t.info >= t.info_at)
			line(t.stale ? "\tssid test AP other" : "\tssid " SSID, arg);
	} else {
		assert(!strcmp(argv[3], "scan") && !strcmp(argv[4], "dump"));
		line("\tSSID: test AP other", arg);
		if (!t.stale) line("\tSSID: " SSID, arg);
	}
	return 0;
}

static void setup(void)
{
	memset(&t, 0, sizeof(t));
	t.prefix = "24";
	t.ntp = "";
	conf = TEST_CONF;
	unlink(WPA_PID);
	unlink(WPA_SUP);
	unlink(WPA_CONF);
	unlink(STA_WAIT);
	unlink(DHCP_SUP);
	assert(!put_file(WLAN "operstate", "dormant\n"));
	assert(!put_file(CFG, ""));
	assert(!put_file(UDP, "  1: 00000000:0043 00000000:0000\n"));
}

static void supervised(void)
{
	assert(!put_file(WPA_PID, "200\n"));
	assert(!put_file(WPA_SUP, "100\n"));
	assert(!put_file(WPA_CONF, TEST_CONF "\n"));
	t.child = t.sup = 1;
}

static void test_wpa(void)
{
	setup(); supervised();
	t.exit_after = 2;
	stop_wpa();
	assert(t.signals == 1 && !t.direct && !t.broadcast && t.ticks == 2);
	assert(access(WPA_PID, F_OK) && access(WPA_SUP, F_OK));
	setup(); supervised();
	t.sup = 0;
	stop_wpa();
	assert(t.signals == 1 && t.direct == 1 && !t.broadcast && !t.ticks);
	setup();
	stop_wpa();
	assert(!t.signals && !t.direct && t.broadcast == 1);
	setup(); supervised();
	t.exit_after = 99;
	stop_wpa();
	assert(t.signals == 1 && t.broadcast == 1 && t.ticks == 15);
	setup();
	t.reject = 1;
	start_wpa();
	assert(t.attempts == 2 && t.ticks == 24 && !strcmp(conf, WPA_DEFAULT));
	char path[512];
	assert(!read_line(WPA_CONF, path, sizeof(path)) && !strcmp(path, WPA_DEFAULT));
	setup();
	assert(!put_file(WPA_SUP, "-1\n") && !put_file(WPA_PID, "1\n"));
	stop_wpa();
	assert(!t.signals && !t.direct && t.broadcast == 1);
	puts("PASS: WPA one TERM, timeout, fallback, malformed PIDs");
}

static void test_softap(void)
{
	setup();
	connect_wifi(1);
	assert(!strcmp(t.state, "AP_FAILED") && !t.attempts && !t.reset && t.errors);
	setup();
	t.phy = t.server = 1;
	t.info_at = 4;
	t.prefix = "27";
	connect_wifi(1);
	assert(!strcmp(t.state, "AP_ACTIVE") && !strcmp(t.mask, MASK_27));
	assert(!strcmp(t.daemon_file, DHCP_27));
	assert(t.info == 4 && t.up == 1 && t.pre == 1 && !t.reset && t.ap_running == 1);
	setup();
	t.phy = 1;
	connect_wifi(1);
	assert(!strcmp(t.state, "AP_DHCP_FAILED") && !strcmp(t.mask, MASK_24));
	setup();
	t.phy = t.bad_sdio = 1;
	connect_wifi(1);
	assert(!strcmp(t.state, "AP_FAILED") && t.info == 2 && t.reset == 1 && !t.up);
	setup();
	t.phy = 1;
	t.info_at = 99;
	connect_wifi(1);
	assert(!strcmp(t.state, "AP_FAILED") && t.info == 20 && t.reset == 1);
	setup();
	struct log_delta log;
	log_mark(&log);
	assert(!ap_wait(&log) && t.ticks == 10);
	puts("PASS: AP modes, SSID delay, retry limits, old/new SDIO errors, DHCP");
}

static void test_settings(void)
{
	setup();
	t.ntp = "none"; sync_time(); assert(!t.ntps);
	t.ntp = "time.test"; sync_time(); assert(t.ntps == 1 && !strcmp(t.host, t.ntp));
	t.ntp = ""; sync_time(); assert(t.ntps == 2 && !strcmp(t.host, "pool.ntp.org"));
	t.busy = 1; sync_time(); assert(t.ntps == 2);
	t.busy = 0; t.native_busy = 1; sync_time(); assert(t.ntps == 2);
	t.native_busy = 0; t.ntp = NULL; sync_time(); assert(t.ntps == 2);
	t.ntp = "rtc.test"; t.rtc = 1; sync_time();
#if defined(TAB5) && NTP_NATIVE
	assert(t.ntps == 3 && !t.connected);
	t.ntp_rc = 1; assert(wifi_ntp_sync(t.host));
	t.ntp_rc = 0; assert(!wifi_ntp_sync(t.host) && !t.synced);
#elif defined(TAB5)
	assert(t.ntps == 2 && t.connected == 1);
	t.ntp_rc = 1; assert(wifi_ntp_sync(t.host) && !t.synced);
	t.ntp_rc = 0; assert(!wifi_ntp_sync(t.host) && t.synced == 1);
#else
	assert(t.ntps == 3 && !t.connected);
#endif
	t.prefix = "27";
	struct subnet net = ap_subnet();
	assert(!strcmp(net.mask, MASK_27) && !strcmp(net.file, DHCP_27));
	FILE *f = fopen(DHCP_27, "r");
	char content[512] = "";
	assert(f && fread(content, 1, sizeof(content)-1, f));
	fclose(f);
	assert(!strcmp(content, "start 192.168.4.2\nopt subnet " MASK_27 "\nmax_leases 10\n"));
	t.prefix = "28"; assert(!strcmp(ap_subnet().mask, MASK_24));
	t.prefix = ""; assert(!strcmp(ap_subnet().mask, MASK_24));
	t.prefix = "27";
	assert(!put_file(DHCP_24, "no subnet line\n"));
	assert(!strcmp(ap_subnet().mask, MASK_24));
	setup();
	t.phy = 1;
	assert(!put_file(RUN "status.txt", "status=AP_DHCP_FAILED\nwifi_mode=ap\nssid=" SSID "\n"));
	ap_dhcp_status(); assert(!*t.state);
	t.server = 1; t.stale = 1; ap_dhcp_status(); assert(!*t.state);
	t.stale = 0; ap_dhcp_status();
	assert(!strcmp(t.state, "AP_ACTIVE") && !strcmp(t.mask, MASK_24));
	t.state[0] = 0;
	assert(!put_file(RUN "status.txt", "status=CONNECTED\n"));
	ap_dhcp_status(); assert(!*t.state);
	assert(!put_file(RUN "status.txt", "status=AP_DHCP_FAILED\nwifi_mode=ap\nssid=" SSID "\nnetmask=" MASK_27 "\n"));
	assert(!put_file(UDP, "  1: 00000000:0044 00000000:0043\n"));
	ap_dhcp_status(); assert(!*t.state);
	assert(!put_file(UDP, "  1: 00000000:0043 00000000:0000\n"));
	ap_dhcp_status(); assert(!strcmp(t.state, "AP_ACTIVE") && !strcmp(t.mask, MASK_27));
	puts("PASS: NTP selection and RTC, synchronized AP prefix, stale DHCP check");
}

static void test_state(void)
{
	setup();
	t.client = 1;
	assert(!put_file(STA_WAIT, ""));
	wifi_link(); assert(!t.ntps && !t.leases);
	assert(!put_file(WLAN "operstate", "up\n"));
	wifi_link(); assert(!access(STA_WAIT, F_OK) && !t.ntps);
	t.addr = 1; wifi_link(); wifi_link();
	assert(access(STA_WAIT, F_OK) && t.ntps == 1 && !t.leases);
	setup(); supervised();
	assert(!put_file(STA_WAIT, ""));
	t.online_at = 1;
	assert(!apply_wpa_hup() && t.hup == 1 && !access(STA_WAIT, F_OK));
	assert(!strcmp(t.state, "DHCP_FAILED") && t.leases == 1 && !t.ntps);
	t.addr = 1; wifi_link(); assert(t.leases == 2 && t.ntps == 1 && access(STA_WAIT, F_OK));
	setup(); supervised();
	t.client = t.online_at = 1;
	assert(!apply_wpa_hup() && t.released == 1 && t.renewed == 1);
	assert(apply_wpa_hup() && t.hup == 2);
	t.ap = 1; assert(apply_wpa_hup() && t.hup == 2);
	setup();
	t.addr = t.online_at = 1;
	connect_wifi(0);
	assert(t.countries == 1 && t.up == 1 && t.pre == 1 && t.assoc == 1 && t.leases == 1 && t.ntps == 1);
	setup();
	connect_wifi(0);
	assert(!strcmp(t.state, "AUTH_FAILED") && !t.leases && !access(STA_WAIT, F_OK));
	t.stale = 1;
	connect_wifi(0);
	assert(!strcmp(t.state, "SSID_NOT_FOUND") && !t.up);
	puts("PASS: STA, HUP, DHCP, delayed lease and exact scan matching");
}

int main(int argc, char **argv)
{
	const char *dirs[] = {"run", "etc", "boot", "proc", "proc/net", "dev", "usr", "usr/lib", "usr/lib/board", "usr/sbin",
			      "sys", "sys/class", "sys/class/net", "sys/class/net/wlan0", "sbin", "var"};
	for (size_t i = 0; i < sizeof(dirs)/sizeof(*dirs); i++) {
		char path[512];
		snprintf(path, sizeof(path), ROOT "/%s", dirs[i]);
		assert(!mkdir(path, 0700) || errno == EEXIST);
	}
	const char *tools[] = {STATUS_BIN, NTP_BIN, DHCP_CLIENT, DHCP_SERVER};
	for (size_t i = 0; i < sizeof(tools)/sizeof(*tools); i++)
		assert(!put_file(tools[i], "") && !chmod(tools[i], 0700));
	assert(!put_file(DHCP_24, "start 192.168.4.2\nopt subnet " MASK_24 "\nmax_leases 10\n"));
	struct { const char *name; void (*run)(void); } groups[] = {
		{"wpa", test_wpa}, {"softap", test_softap}, {"settings", test_settings}, {"state", test_state},
	};
	for (size_t i = 0; i < sizeof(groups)/sizeof(*groups); i++) {
		if (argc == 1 || !strcmp(argv[1], groups[i].name)) {
			groups[i].run();
			if (argc != 1) return 0;
		}
	}
	return argc == 1 ? 0 : 2;
}
