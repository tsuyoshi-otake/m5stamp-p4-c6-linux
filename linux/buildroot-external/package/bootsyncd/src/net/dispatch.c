// SPDX-License-Identifier: GPL-2.0-only
#include "net.h"

int start_network(void)
{
	unlink(RUN ".sta-wait");
	set_debug();
	int rc = load_sdio();
	if (rc) return rc;
	write_node(ROOT "/proc/sys/kernel/modprobe", "\n");
	int ap = select_conf();
	boot_hostname();
	for (int i = 0; i < 30; i++) {
		if (wlan_present()) {
			connect_wifi(ap);
			return 0;
		}
		wait_seconds(1);
	}
	note("M3-lab: wlan0 did not appear");
	return 0;
}

void stop_network(void)
{
	unlink(RUN ".sta-wait");
	stop_udhcpd();
	stop_wpa();
	process("udhcpc", SIGTERM);
	set_iface("wlan0", NULL, NULL, 0);
	clear_wpa();
}

int reload_network(void)
{
	stop_network();
	wait_seconds(1);
	return start_network();
}

static void board_setting(const char *key, const char *program, const char *arg)
{
	if (access(program, X_OK))
		note("ES_CONFIG: %s applies to Tab5 only; ignored", key);
	else if (CMD(program, arg))
		note("ES_CONFIG: %s apply failed", key);
}

static int contains(const char *name, const char *const list[])
{
	for (; *list; list++) if (!strcmp(name, *list)) return 1;
	return 0;
}

static void host_change(void)
{
	char name[256];
	if (setting(ROOT "/tmp/config.txt","hostname",name,sizeof(name)) || !*name)
		read_line(ROOT "/etc/hostname",name,sizeof(name));
	set_host(name);
}

int dispatch(char *keys, int single)
{
	static const char *const reboot[] = {
		"ssh_password_auth", "sdio_mhz", "watchdog", "lp_core", "lp_program",
		"lp_period", "deepsleep",
#ifdef TAB5
		"camera",
#endif
		NULL
	};
	static const char *const credentials[] = {
		"wifi_ssid", "wifi_psk", "wifi_pmf", "ssid", "wpa_supplicant.conf", NULL
	};
	int full = 0, hup = 0, region = 0;
	const char *sep = " \t\r\n";
	/* Country precedes the cap even if a later writer requested it. */
	for (const char *p = keys; *p;) {
		p += strspn(p, sep);
		size_t n = strcspn(p, sep);
		if (n == 7 && !strncmp(p, "country", n)) {
			region = !apply_country(1);
			break;
		}
		p += n;
	}
	char *save;
	for (char *k = strtok_r(keys, sep, &save); k; k = strtok_r(NULL, sep, &save)) {
		if (!strcmp(k, "full") || !strcmp(k, "wifi_mode")) full = 1;
		else if (contains(k, reboot)) note("ES_CONFIG: %s= changed; applies at the next boot", k);
		else if (!strcmp(k,"maxcpus")) note("ES_CONFIG: maxcpus= has no effect; the CPU count is built into the image");
		else if (!strcmp(k,"ext5v_en") || !strcmp(k,"ext_ant_en") || !strcmp(k,"charger"))
			board_setting(k,ROOT "/usr/sbin/tab5-rails", !strcmp(k,"charger") ? "charger" : NULL);
		else if (!strcmp(k,"brightness")) board_setting(k,ROOT "/etc/init.d/S07backlight","apply");
		else if (!strcmp(k,"text_color")) board_setting(k,ROOT "/etc/init.d/S07textcolor","apply");
		else if (!strncmp(k,"autorun",7) || !strcmp(k,"auto_reboot") ||
			 !strcmp(k,"country") || !strcmp(k,"ntp_server")) continue;
		else if (!strcmp(k,"debug")) set_debug();
		else if (!strcmp(k,"hostname")) host_change();
		else if (!strcmp(k,"wifi_txpower")) { if (!region) txpower_apply("live"); }
		else if (!strcmp(k,"wifi_link")) wifi_link();
		else if (!strcmp(k,"ap_dhcp_status")) ap_dhcp_status();
		else if (!strcmp(k,"channel") || !strcmp(k,"wifi_ap_prefix")) { if (select_conf()) full = 1; }
		else if (contains(k, credentials)) hup = 1;
		else if (!strcmp(k,"c6link")) {
			int rc = recover_link(single);
			if (rc < 0) return 1;
			if (rc) full = 1;
		} else {
			note("ES_CONFIG: %s has no targeted apply; restarting the network", k);
			full = 1;
		}
	}
	if (!full && hup && apply_wpa_hup()) {
		note("M3-lab: Wi-Fi reload without a restart failed; restarting the network");
		full = 1;
	}
	return full ? reload_network() : 0;
}
