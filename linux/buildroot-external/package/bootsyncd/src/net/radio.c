// SPDX-License-Identifier: GPL-2.0-only
/* Locked regulatory and TX-power changes. bootsyncd watches the desired
 * limit and the last verified (ifindex, limit) pair across reconnects. */
#include "net.h"
#include <limits.h>

#define IW ROOT "/usr/sbin/iw"
#define HELPER ROOT "/usr/lib/board/link-txpower"
#define DEFAULT_POWER ROOT "/etc/board/wifi-txpower"
#define POWER RUN "wifi-txpower"
#define VERIFIED POWER ".done"
#define PRE_SCAN POWER ".pre"
#define UNDO POWER ".auto"

static void line(const char *path, char *out, size_t cap)
{
	if (read_line(path, out, cap))
		out[0] = 0;
}

static int limit(const char *value)
{
	if (!strcmp(value, "8") || !strcmp(value, "9"))
		return value[0] - '0';
	if (value[0] == '1' && value[1] >= '0' && value[1] <= '9' && !value[2])
		return 10 + value[1] - '0';
	return !strcmp(value, "20") ? 20 : 0;
}

/* The board default is 11 dBm on Tab5 and automatic on Stamp. */
static int desired_power(int quiet)
{
	char value[64], board[16];
	int cap;

	if (setting(select_cfg(), "wifi_txpower", value, sizeof(value)))
		value[0] = 0;
	if (!strcmp(value, "auto"))
		return 0;
	cap = limit(value);
	if (cap)
		return cap;

	line(DEFAULT_POWER, board, sizeof(board));
	cap = limit(board);
	if (*value && !quiet)
		note("M3-lab: CONFIG ERROR: wifi_txpower=%s is not 8-20 or auto; using %s",
		     value, cap ? board : "auto");
	return cap;
}

static void record_limit(const char *index, int dbm)
{
	char record[48];
	snprintf(record, sizeof(record), "%s %d\n", *index ? index : "-", dbm);
	put_file(VERIFIED, record);
}

static void restore_auto(int previous, int country, int up)
{
	char pre[16], state[32];
	line(PRE_SCAN, pre, sizeof(pre));
	if (!previous && !*pre && access(UNDO, F_OK))
		return;
	/* Keep both kinds of limit history until the driver accepts auto.
	 * A pre-scan limit may be the only record during a handshake. */
	put_file(UNDO, "");
	if (!up && (*pre || country)) {
		line(WLAN "operstate", state, sizeof(state));
		if (strcmp(state, "up"))
			return;
	}
	if (CMD(IW, "dev", "wlan0", "set", "txpower", "auto")) {
		note("M3-lab: could not restore automatic Wi-Fi TX power; will retry");
		return;
	}
	unlink(VERIFIED);
	unlink(PRE_SCAN);
	unlink(UNDO);
	note("M3-lab: Wi-Fi TX power back to the C6 default");
}

static int set_limit(int dbm)
{
	char mbm[16];
	snprintf(mbm, sizeof(mbm), "%d", dbm * 100);
	return CMD(IW, "dev", "wlan0", "set", "txpower", "limit", mbm);
}

static void power_line(const char *p, void *arg)
{
	char *reported = arg;
	p += strspn(p, " \t");
	if (*reported || strncmp(p, "txpower ", 8))
		return;
	p += 8;
	size_t n = strspn(p, "0123456789");
	if (!n || n > 2) {
		strcpy(reported, "?");
		return;
	}
	memcpy(reported, p, n);
	reported[n] = 0;
}

/* Older root filesystems can lack the verified nl80211 helper. */
static void iw_limit(const char *index, int dbm, const char *value)
{
	const char *args[] = { IW, "dev", "wlan0", "info", NULL };
	char reported[3] = "";
	if (set_limit(dbm)) {
		note("M3-lab: could not set the Wi-Fi TX power limit (%d dBm)", dbm);
		return;
	}
	if (stream_command(args, power_line, reported) || (*reported && strcmp(reported, value))) {
		record_limit("-", dbm);
		note("M3-lab: Wi-Fi TX power requested %d dBm but C6 reports %s dBm; will retry",
		     dbm, *reported ? reported : "?");
		return;
	}
	record_limit(index, dbm);
	unlink(PRE_SCAN);
	note("M3-lab: Wi-Fi TX power limit %d dBm (the C6 reports %s dBm)",
	     dbm, *reported ? reported : "?");
}

void txpower_apply(const char *phase)
{
	int pre = !strcmp(phase, "pre");
	int country = !strcmp(phase, "country");
	int up = !strcmp(phase, "up");
	int dbm = desired_power(pre);
	char value[16], text[24] = "", record[48], state[32], index[24];

	snprintf(value, sizeof(value), "%d", dbm);
	if (dbm)
		snprintf(text, sizeof(text), "%d\n", dbm);
	put_file(POWER, text);
	if (pre) {
		if (dbm) {
			if (set_limit(dbm))
				note("M3-lab: could not set the Wi-Fi TX power limit before the scan (%d dBm)", dbm);
			else
				put_file(PRE_SCAN, text);
		}
		return;
	}

	line(VERIFIED, record, sizeof(record));
	char *old = strchr(record, ' ');
	int previous = old ? limit(old + 1) : 0;
	if (!dbm) {
		restore_auto(previous, country, up);
		return;
	}
	/* A region change can drop the old limit without changing ifindex.
	 * Invalidate it even when the replacement has to wait for link-up. */
	if (country && previous)
		record_limit("-", previous);
	unlink(UNDO);
	line(WLAN "operstate", state, sizeof(state));
	if (!up && strcmp(state, "up"))
		return;
	line(WLAN "ifindex", index, sizeof(index));
	if (access(HELPER, X_OK)) {
		iw_limit(index, dbm, value);
		return;
	}
	if (*index && !CMD(HELPER, index, value)) {
		char after[24], now[32];
		line(WLAN "ifindex", after, sizeof(after));
		line(WLAN "operstate", now, sizeof(now));
		if (!strcmp(index, after) && (!strcmp(now, "up") || (up && !strcmp(now, state)))) {
			record_limit(index, dbm);
			unlink(PRE_SCAN);
			note("M3-lab: Wi-Fi TX power limit %d dBm (driver verified)", dbm);
			return;
		}
	}
	record_limit("-", dbm);
	note("M3-lab: could not verify the Wi-Fi TX power limit (%d dBm); will retry", dbm);
}

static void country_record(const char *state, const char *want, const char *got)
{
	char record[128];
	int generation = read_int(DONE);
	if (!*got)
		got = "unknown";
	snprintf(record, sizeof(record),
		 "generation=%d\nstate=%s\nrequested=%s\napplied=%s\n",
		 generation == INT_MAX ? 1 : generation + 1, state, want, got);
	put_file(RUN ".netapply.country", record);
	note("M3-lab: Wi-Fi country requested=%s applied=%s result=%s", want, got, state);
}

static int letters(const char *cc)
{
	return cc[0] >= 'A' && cc[0] <= 'Z' && cc[1] >= 'A' && cc[1] <= 'Z';
}

/* Return the first global record, ignoring any subsequent per-PHY ones. */
static void country_line(const char *p, void *arg)
{
	char *got = arg;
	if (*got || strncmp(p, "country ", 8))
		return;
	p += 8;
	if ((letters(p) || !strncmp(p, "00", 2)) && p[2] == ':') {
		memcpy(got, p, 2);
		got[2] = 0;
	}
}

static void country_readback(char got[3])
{
	const char *args[] = { IW, "reg", "get", NULL };
	*got = 0;
	if (stream_command(args, country_line, got))
		*got = 0;
}

static int read_country(const char *file, char *cc)
{
	struct stat st;
	*cc = 0;
	int rc = stat(file, &st);
	if (rc && errno == ENOENT)
		return 0;
	if (rc || !S_ISREG(st.st_mode) || setting(file, "country", cc, 64)) {
		note("M3-lab: CONFIG ERROR: cannot read %s; country not changed", file);
		country_record("failed", "unreadable", "unknown");
		return 1;
	}
	if (!*cc)
		return 0;
	for (char *p = cc; *p; p++)
		if (*p >= 'a' && *p <= 'z')
			*p -= 'a' - 'A';
	if (letters(cc) && !cc[2])
		return 0;
	note("M3-lab: CONFIG ERROR: country is not a two-letter code; not changed");
	country_record("failed", "invalid", "unknown");
	return 1;
}

static const char *wpa_country_file(int live, char *active, size_t cap)
{
	/* A generated network must not inherit another file's country. */
	if (!live)
		return conf;
	line(RUN ".es-wpa-conf", active, cap);
	if (*active)
		return active;
	if (!access(ROOT "/boot/wpa_supplicant.conf", F_OK))
		return ROOT "/boot/wpa_supplicant.conf";
	if (!access(ROOT "/tmp/wpa_supplicant.conf", F_OK))
		return ROOT "/tmp/wpa_supplicant.conf";
	return WPA_DEFAULT;
}

int apply_country(int live)
{
	char cc[64], got[3], active[512];
	if (read_country(select_cfg(), cc))
		return 1;
	if (!*cc && read_country(wpa_country_file(live, active, sizeof(active)), cc))
		return 1;
	if (!*cc)
		strcpy(cc, "00");

	country_readback(got);
	if (strcmp(got, cc)) {
		CMD(IW, "reg", "reload");
		if (CMD(IW, "reg", "set", cc)) {
			country_record("failed", cc, "unknown");
			return 1;
		}
		/* A successful set alone does not confirm cfg80211 accepted it. */
		for (int i = 0; i < 3; i++) {
			if (i)
				wait_seconds(1);
			country_readback(got);
			if (!strcmp(got, cc))
				break;
		}
		if (strcmp(got, cc)) {
			char state[32];
			line(WLAN "operstate", state, sizeof(state));
			country_record(!strcmp(state, "up") ? "restart-required" : "failed", cc, got);
			return 1;
		}
		note("M3-lab: regulatory domain %s (driver verified)", cc);
	}
	country_record("applied", cc, got);
	if (live)
		txpower_apply("country");
	return 0;
}
