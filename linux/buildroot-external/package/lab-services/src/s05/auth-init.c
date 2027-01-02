// SPDX-License-Identifier: GPL-2.0-only
/* Manufacture defaults only while Linux has exclusive use of the FAT. */
#include "auth.h"
#include <sys/random.h>

static int copy_text(FILE *in, FILE *out, int terminate)
{
	char block[1024];
	size_t n;
	int last = '\n';
	while ((n = fread(block, 1, sizeof(block), in))) {
		if (fwrite(block, 1, n, out) != n) return -1;
		last = block[n-1];
	}
	if (terminate && last != '\n' && fputc('\n', out) == EOF) return -1;
	return ferror(in) || !feof(in) ? -1 : 0;
}

static int seed(const char *src, const char *dst, const char *prefix)
{
	if (!access(dst, F_OK)) return 0;
	if (errno != ENOENT) return -1;
	FILE *in = auth_read(src);
	if (!in) return errno == ENOENT ? 0 : -1;
	const char *tmp = P("/boot/.seed.tmp");
	FILE *out = private_file(tmp);
	if (!out) { fclose(in); return -1; }
	int failed = fputs(prefix, out) == EOF || copy_text(in, out, 0);
	if (fclose(in)) failed = 1;
	return publish(out, tmp, dst, failed);
}

int init_defaults(void)
{
	if (seed(P("/proc/cmdline"), P("/boot/cmdline.txt"),
		 "# Reference only: a copy of /proc/cmdline. Editing this file has no effect.\n") ||
	    seed(BOARD_WIFI, WPA, "")) return -1;
	if (!access(CONFIG_TXT, F_OK)) return 0;
	if (errno != ENOENT) return -1;

	const char *tmp = P("/boot/.config.tmp");
	FILE *out = private_file(tmp);
	if (!out) return -1;
#if M5_TAB5
	char name[35] = "";
	FILE *host = auth_read(P("/etc/board/default-hostname"));
	if (host) {
		if (!fgets(name, sizeof(name), host)) name[0] = 0;
		name[strcspn(name, "\r\n")] = 0;
		fclose(host);
	}
	const char *hostname = *name ? name : "tab5";
	fputs("# Tab5 Boot & Hardware Configuration\n"
	      "# Device: M5Stack Tab5 (ESP32-P4 + C6 SDIO)\n"
	      "# Limit SoftAP subnet probes to .1 through .30. Use 24 for static IPs above .30.\n", out);
#else
	const char *hostname = "stamp-p4";
	fputs("# Stamp-P4 Boot & Hardware Configuration\n"
	      "# Device: M5Stamp ESP32-P4 + C6 SDIO (Stamp-P4)\n"
	      "# SoftAP uses .1 through .30. Use 24 for static IPs above .30.\n", out);
#endif
	fprintf(out, "wifi_ap_prefix=27\n# hostname is applied at boot by S40network.\nhostname=%s\n",
		hostname);
	fputs("# wifi_mode: ap or sta.  Leave unset to auto-detect from mode=2 in wpa_supplicant.conf.\n"
	      "#wifi_mode=ap\n"
	      "# wifi_ssid/wifi_psk replace wpa_supplicant.conf (station, or SoftAP with wifi_mode=ap).\n"
	      "#wifi_ssid=MyRouter\n#wifi_psk=MyPassphrase\n"
	      "# Optional management frame protection (802.11w) with wifi_psk.\n"
	      "#wifi_pmf=1\n# Keys only over SSH; needs an authorized_keys file on this drive.\n"
	      "#ssh_password_auth=no\n# root SSH login is key-only: put a root_authorized_keys file on this drive\n"
	      "# (#37).  su uses root_password= in credentials.txt.\n"
	      "# LP core program (lp.bin built with ESP-IDF, see README): always runs it\n"
	      "# all the time, sleep only during Deep Sleep, off never.\n"
	      "#lp_core=always\n#lp_program=lp.bin\n#lp_period=1s\n"
	      "# maxcpus is fixed in the DTB; this file does not change the CPU count.\n", out);
	return publish(out, tmp, CONFIG_TXT, 0);
}

/* Nonblocking getrandom reports EAGAIN before CRNG seeding. Retry only
 * that condition for up to 20 seconds. Never invent a fallback secret. */
static int random_string(char *dst, size_t len, const char *alphabet)
{
	size_t symbols = strlen(alphabet);
	size_t limit = 256 - 256 % symbols;
	unsigned char bytes[64];
	unsigned retries = 20;
	while (len) {
		ssize_t n = getrandom(bytes, sizeof(bytes), GRND_NONBLOCK);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == EAGAIN && retries) { --retries; sleep(1); continue; }
		if (n <= 0) {
			boot_log("ES_CREDENTIALS FAIL: kernel random source unavailable");
			return -1;
		}
		for (ssize_t i = 0; i < n && len; i++)
			if (bytes[i] < limit) { *dst++ = alphabet[bytes[i] % symbols]; --len; }
		clear_secret(bytes, sizeof(bytes));
	}
	*dst = 0;
	return 0;
}

/* Accept a BOM only at byte zero. The first active definition wins. */
static int has_key(FILE *in, const char *name)
{
	char *line = NULL;
	size_t cap = 0, len = strlen(name);
	int first = 1, result = -1;
	ssize_t n;
	while ((n = getline(&line, &cap, in)) >= 0) {
		if (memchr(line, 0, n)) goto out;
		char *p = line;
		if (first && !strncmp(p, BOM, 3)) p += 3;
		first = 0;
		p += strspn(p, " \t");
		if (strncmp(p, name, len)) continue;
		p += len;
		if (p[strspn(p, " \t")] == '=') { result = 1; goto out; }
	}
	if (feof(in) && !ferror(in)) result = 0;
out:
	if (line) clear_secret(line, cap);
	free(line);
	return result;
}

static int add_channel(int channel)
{
	FILE *in = auth_read(CONFIG_TXT);
	if (!in) return -1;
	int found = has_key(in, "channel");
	if (found || fseek(in, 0, SEEK_SET)) {
		fclose(in);
		return found == 1 ? 0 : -1;
	}
	const char *tmp = P("/boot/.channel.tmp");
	FILE *out = private_file(tmp);
	if (!out) { fclose(in); return -1; }
	int bad = copy_text(in, out, 0);
	if (fclose(in)) bad = 1;
	fprintf(out, "\n# SoftAP channel (1-13), applied by S40network.\nchannel=%d\n", channel);
	return publish(out, tmp, CONFIG_TXT, bad);
}

/* Identify the shipped AP, never replace a file with custom credentials. */
static int default_wifi(void)
{
	FILE *in = auth_read(WPA);
	if (!in) return errno == ENOENT ? 1 : -1;
	int ssid = 0, psk = 0, bad = 0;
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, in)) >= 0) {
		if (memchr(line, 0, n)) { bad = 1; break; }
		char *p = line + strspn(line, " \t");
		p[strcspn(p, "\r\n")] = 0;
		if (!strncmp(p, "ssid=", 5)) ssid += !strcmp(p, "ssid=\"m5\"") ? 1 : 2;
		if (!strncmp(p, "psk=", 4)) psk += !strcmp(p, "psk=\"m5stamp-p4-c6\"") ? 1 : 2;
	}
	if (line) clear_secret(line, cap);
	free(line);
	if (!feof(in) || ferror(in)) bad = 1;
	fclose(in);
	return bad ? -1 : (ssid == 1 && psk == 1);
}

static int write_wifi(const char *id, const char *psk, int channel)
{
	const char *tmp = P("/boot/.wifi.tmp");
	FILE *out = private_file(tmp);
	if (!out) return -1;
	fprintf(out, "update_config=0\nap_scan=1\n\n"
		"# Issue #4 experiment for Android joins (not for v0.1.0): uncomment\n"
		"# to retry a phone against a plainer AP.  country= adds a Country IE\n"
		"# to beacons and pushes the regdom to the C6.  The pairwise=/group=\n"
		"# lines at the end of network={} come after CCMP and win, forcing\n"
		"# WPA2-TKIP, which also drops 802.11n and bisects the C6 CCMP/HT path.\n"
		"#country=JP\n\nnetwork={\n\tssid=\"m5-%s\"\n\tmode=2\n\tfrequency=%d\n"
		"\tkey_mgmt=WPA-PSK\n\tproto=RSN\n\tpairwise=CCMP\n\tgroup=CCMP\n"
		"\tpsk=\"%s\"\n\t# issue #4 experiment: see the comment above network={}.\n"
		"\t#pairwise=TKIP\n\t#group=TKIP\n}\n", id, 2407 + 5 * channel, psk);
	if (publish(out, tmp, WPA, 0) || add_channel(channel)) return -1;
	return unlink(P("/boot/status.txt")) && errno != ENOENT ? -1 : 0;
}

static int update_credentials(FILE *in, char *pw, char *rpw, char *psk)
{
	static const char symbols[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
	char id[5];
	int wifi = 0;
	if (in) {
		int root = has_key(in, "root_password");
		if (root) return root == 1 ? 0 : -1;
		if (fseek(in, 0, SEEK_SET)) return -1;
	} else {
		wifi = default_wifi();
		if (wifi < 0 || random_string(id, 4, "0123456789ABCDEF") ||
		    random_string(pw, 12, symbols) || (wifi && random_string(psk, 12, symbols)))
			return -1;
	}
	if (random_string(rpw, 12, symbols)) return -1;

	const char *tmp = P("/boot/.credentials.tmp");
	FILE *out = private_file(tmp);
	if (!out) return -1;
	int bad = 0;
	if (in) bad = copy_text(in, out, 1);
	else fprintf(out, "# Stamp-P4 credentials, generated on first boot.\n"
		     "# password= is the SSH/console password of user m5.  Edit and save it:\n"
		     "# it is applied a few seconds later and at every boot.\n"
		     "# root_password= is the su password of root (#37), same rules.\n"
		     "# The Wi-Fi settings in effect are wpa_supplicant.conf (ssid/psk) and\n"
		     "# config.txt (channel=); ssid/psk below are the generated values.\n"
		     "device_id=%s\npassword=%s\n", id, pw);
	fprintf(out, "root_password=%s\n", rpw);
	if (wifi) {
		int channel = id[0] <= '4' ? 1 : id[0] <= 'A' ? 6 : 11;
		fprintf(out, "ssid=m5-%s\npsk=%s\n", id, psk);
		bad = fflush(out) || write_wifi(id, psk, channel);
	}
	if (publish(out, tmp, CREDS, bad)) return -1;
	boot_log("ES_CREDENTIALS NEW: %s", in ? "root account added" :
		 wifi ? "accounts and SoftAP generated" : "accounts generated, custom Wi-Fi kept");
#if M5_TAB5
	boot_log("ES_CREDENTIALS: read /tmp/credentials.txt as root on the serial console");
	if (write_text(P("/run/.es-creds-new"), "", 0600))
		boot_log("ES_CREDENTIALS WARN: cannot set first boot flag");
#else
	boot_log("ES_CREDENTIALS: read credentials.txt on the USB drive or /tmp/credentials.txt as root");
#endif
	return 1;
}

int init_credentials(void)
{
	FILE *in = auth_read(CREDS);
	if (!in && errno != ENOENT) return -1;
	char pw[13], rpw[13], psk[13];
	int result = update_credentials(in, pw, rpw, psk);
	if (in) fclose(in);
	clear_secret(pw, sizeof(pw));
	clear_secret(rpw, sizeof(rpw));
	clear_secret(psk, sizeof(psk));
	if (result < 0) boot_log("ES_CREDENTIALS FAIL: could not prepare credentials");
	return result;
}
