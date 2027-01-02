// SPDX-License-Identifier: GPL-2.0-only
/* The foreground DHCP client and supervised supplicant survive S40network.
 * Waiting here costs no extra process, including on NOMMU. */
#include "wifi.h"

#define SUPPLICANT ROOT "/usr/sbin/wpa_supplicant"
#define WPA_SUP RUN ".es-wpa-sup"
#define WPA_PID RUN ".es-wpa-pid"
#define WPA_CONF RUN ".es-wpa-conf"
#define STA_WAIT RUN ".sta-wait"
#define DHCP_CLIENT ROOT "/sbin/udhcpc"
#ifndef NTP_NATIVE
#define NTP_NATIVE 1
#endif
#if NTP_NATIVE
#define NTP_BIN ROOT "/usr/lib/board/ntp-once"
#else
#define NTP_BIN ROOT "/usr/sbin/ntpd"
#endif
#define SSH_INIT ROOT "/etc/init.d/S85ssh"

static int signal_pid(int pid, int sig)
{
#if defined(NET_TEST) && !defined(kill)
	(void)pid;
	(void)sig;
	return 0;
#else
	return pid > 1 && !kill(pid, sig);
#endif
}

void stop_udhcpd(void)
{
	int pid = read_int(DHCP_SUP);
	unlink(DHCP_SUP);
	signal_pid(pid, SIGTERM);
	process("udhcpd", SIGTERM);
}

void stop_wpa(void)
{
	/* One TERM only during normal teardown. A second TERM can interrupt
	 * the C6 AP -> STA transition and leave the next interface without a MAC. */
	int sup = read_int(WPA_SUP);
	unlink(WPA_SUP);
	if (!signal_pid(sup, SIGTERM)) {
		int pid = read_int(WPA_PID);
		if (signal_pid(pid, 0))
			signal_pid(pid, SIGTERM);
		else
			process("wpa_supplicant", SIGTERM);
	}
	unlink(WPA_PID);
	for (int i = 0; i < 15 && process("wpa_supplicant", 0); i++) {
		if (i == 10)
			process("wpa_supplicant", SIGTERM);
		wait_seconds(1);
	}
}

int save_supervisor(const char *path, pid_t pid)
{
	char number[24];
	if (pid <= 1)
		return -1;
	snprintf(number, sizeof(number), "%ld\n", (long)pid);
	if (!put_file(path, number))
		return 0;
	/* Never leave a supervisor we cannot stop at the next reload. */
	signal_pid(pid, SIGTERM);
	return -1;
}

static int spawn_wpa(void)
{
	char path[512];
	int n = snprintf(path, sizeof(path), "%s\n", conf);
	if (n < 0 || (size_t)n >= sizeof(path) || put_file(WPA_CONF, path))
		return -1;
	pid_t pid = SPAWN(RESPAWN_BIN, "-d", "5", "-p", WPA_PID, "--",
			  SUPPLICANT, "-q", "-i", "wlan0", "-c", conf);
	if (save_supervisor(WPA_SUP, pid))
		return -1;
	/* A fragmented pool can prevent the first exec. Allow the supervisor
	 * its five-second retries before declaring this configuration bad. */
	for (int i = 0; i < 4; i++) {
		wait_seconds(i ? 6 : 3);
		if (signal_pid(read_int(WPA_PID), 0))
			return 0;
	}
	return -1;
}

void start_wpa(void)
{
	stop_wpa();
	if (!spawn_wpa())
		return;
	note("M3-lab: wpa_supplicant failed with %s; falling back to %s", conf, WPA_DEFAULT);
	conf = WPA_DEFAULT;
	stop_wpa();
	if (spawn_wpa())
		note("M3-lab: wpa_supplicant fallback failed");
}

void ssh_restart(void)
{
	if (!process("inetd", 0) && !access(SSH_INIT, X_OK))
		SPAWN(SSH_INIT, "restart");
}

int wifi_status(const char *state, const char *ip, const char *mask,
		const char *gw, const char *ssid, const char *mode)
{
	if (access(STATUS_BIN, X_OK) ||
	    CMD(STATUS_BIN, state, ip, mask, gw, ssid, mode))
		return -1;
	note("[status] Runtime status updated: status=%s ip=%s", state, ip);
	return 0;
}

#ifdef TAB5
/* Run the one-shot client outside the apply lock. Only a successful
 * time sync may write the RTC. No shell waits alongside ntpd. */
int wifi_ntp_sync(const char *host)
{
#if NTP_NATIVE
	return CMD(NTP_BIN, host);
#else
	if (CMD(NTP_BIN, "-n", "-q", "-p", host))
		return 1;
	return CMD(ROOT "/etc/init.d/S02rtc", "synced");
#endif
}
#endif

static void sync_time(void)
{
	char server[256] = "";
	const char *cfg = select_cfg();
	struct stat st;
	if (access(NTP_BIN, X_OK))
		return;
	if (!stat(cfg, &st)) {
		if (!S_ISREG(st.st_mode) || setting(cfg, "ntp_server", server, sizeof(server)))
			goto failed;
	} else if (errno != ENOENT) {
		goto failed;
	}
	if (!strcmp(server, "none") || process("ntpd", 0) || process("ntp-once", 0))
		return;
	const char *host = *server ? server : "pool.ntp.org";
#if NTP_NATIVE
	/* The client owns both its timeout and the optional RTC writeback.
	 * Never wait here while holding .netapply.lock. */
	SPAWN(NTP_BIN, host);
#else
#ifdef TAB5
	if (!stat(ROOT "/dev/rtc0", &st) && S_ISCHR(st.st_mode)) {
		SPAWN(ROOT "/etc/init.d/S40network", "--ntp-sync", host);
		return;
	}
#endif
	SPAWN(NTP_BIN, "-n", "-q", "-p", host);
#endif
	return;

failed:
	note("M3-lab: CONFIG ERROR: cannot read %s; NTP sync skipped", cfg);
}

static int authorized(void)
{
	char state[24];
	return !read_line(WLAN "operstate", state, sizeof(state)) && !strcmp(state, "up");
}

static void station_status(const char *state, const char *ssid)
{
	wifi_status(state, "none", "none", "none", *ssid ? ssid : "none", "sta");
}

static int run_dhcp(void)
{
	if (access(DHCP_CLIENT, X_OK) ||
	    SPAWN(DHCP_CLIENT, "-f", "-i", "wlan0", "-t", "5", "-T", "3") <= 1)
		return 0;
	for (int i = 0; i < 30; i++) {
		if (has_ip())
			return 1;
		wait_seconds(1);
	}
	return 0;
}

static void lease(int existing)
{
	if (existing && !has_ip())
		return;
	if (existing || run_dhcp()) {
		unlink(STA_WAIT);
		sync_time();
	} else {
		char ssid[128] = "";
		conf_ssid(ssid, sizeof(ssid));
		note("M3-lab: DHCP failed");
		station_status("DHCP_FAILED", ssid);
	}
	ssh_restart();
}

void wifi_link(void)
{
	if (!access(STA_WAIT, F_OK) && authorized())
		lease(process("udhcpc", 0));
}

int apply_wpa_hup(void)
{
	char active[512];
	if (select_conf() || read_line(WPA_CONF, active, sizeof(active)) || strcmp(conf, active))
		return 1;
	int pid = read_int(WPA_PID);
	if (!signal_pid(pid, 0) || !signal_pid(pid, SIGHUP))
		return 1;
	/* Require the old association to disappear before accepting the new one. */
	for (int i = 0; authorized(); i++) {
		if (i == 3)
			return 1;
		wait_seconds(1);
	}
	for (int i = 0; !authorized(); i++) {
		if (i == 15)
			return 1;
		wait_seconds(1);
	}
	if (process("udhcpc", 0)) {
		process("udhcpc", SIGUSR2);
		wait_seconds(1);
		process("udhcpc", SIGUSR1);
	} else {
		lease(0);
	}
	note("M3-lab: Wi-Fi settings applied without a restart (wpa_supplicant reloaded)");
	return 0;
}

struct scan {
	const char *ssid;
	int seen;
};

static void scan_line(const char *line, void *arg)
{
	struct scan *result = arg;
	if (!strncmp(line, "\tSSID: ", 7) && !strcmp(line + 7, result->ssid))
		result->seen = 1;
}

void connect_wifi(int is_ap)
{
	note("M3-lab: wlan0 appeared");
	apply_country(0);
	if (is_ap) {
		start_ap();
		return;
	}

	set_iface("wlan0", NULL, NULL, 0);
	CMD(IW_BIN, "dev", "wlan0", "set", "type", "managed");
	set_iface("wlan0", "0.0.0.0", NULL, 1);
	clear_wpa();
	txpower_apply("pre");
	start_wpa();
	for (int i = 0; i < 60; i++) {
		if (authorized()) {
			note("M3-lab: association complete; configuring IPv4");
			txpower_apply("up");
			lease(0);
			return;
		}
		wait_seconds(1);
	}

	put_file(STA_WAIT, "");
	note("M3-lab: wlan0 link status after timeout");
	command_pass((const char *const[]){IW_BIN, "dev", "wlan0", "link", NULL});
	char ssid[128] = "";
	conf_ssid(ssid, sizeof(ssid));
	struct scan result = {ssid, 0};
	if (*ssid)
		stream_command((const char *const[]){IW_BIN, "dev", "wlan0", "scan", "dump", NULL},
			       scan_line, &result);
	const char *state = result.seen ? "AUTH_FAILED" : "SSID_NOT_FOUND";
	note("M3-lab: wlan0 did not associate (%s)", state);
	station_status(state, ssid);
}
