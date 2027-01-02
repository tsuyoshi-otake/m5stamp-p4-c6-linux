// SPDX-License-Identifier: GPL-2.0-only
/*
 * Network watches for bootsyncd.
 *
 * This deliberately performs no shell execution and allocates no heap.  The
 * daemon supplies network_request(), which may queue the requested S40network
 * action without making this event handler block.
 */
#include "network.h"
#include "watch-io.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h> /* rename */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ""
#endif

#define NETREQ_PATH ROOT "/run/.es-netreq"
#define NETREQ_ACTIVE NETREQ_PATH ".active"
#define C6_OBS_PATH ROOT "/proc/esp32_sdio_h2c_obs"
#define C6_NET_LOCK_PATH ROOT "/run/.netapply.lock"
#define C6_STOCK_LOCK_PATH ROOT "/run/.c6-stock-restore"
#define C6_STATUS_PATH ROOT "/run/status.txt"
#define TXPW_RUN_PATH ROOT "/run/wifi-txpower"
#define TXPW_DONE_PATH ROOT "/run/wifi-txpower.done"
#define TXPW_AUTO_PATH ROOT "/run/wifi-txpower.auto"
#define TXPW_OPERSTATE_PATH ROOT "/sys/class/net/wlan0/operstate"
#define TXPW_IFINDEX_PATH ROOT "/sys/class/net/wlan0/ifindex"
#define STA_WAIT_PATH ROOT "/run/.sta-wait"
#define NETDEV_PATH ROOT "/proc/net/dev"
#define SNMP_PATH ROOT "/proc/net/snmp"

#define WATCH_LINE_MAX 128
#define TXPW_KEY_MAX (WATCH_LINE_MAX * 2 + 1)
#define TRAFFIC_STALL_SAMPLES 3

/* Implemented by the bootsyncd owner.  args is space-separated or empty. */
extern int network_request(const char *verb, const char *args);

enum { FALLBACK_MS = 1000, SAMPLE_MS = 10000 };
static uint64_t sample_at, poll_at;
static uint64_t c6_resume, ap_dhcp_retry, txpw_retry, sta_retry;
static unsigned int c6_miss;
static unsigned int c6_tries;
static unsigned int ap_miss;
static unsigned int ap_tries;
static unsigned int ap_dhcp_miss;
static bool link_up;
static unsigned int txpw_asks;
static unsigned int traffic_stall;
static bool traffic_valid;
static bool traffic_warned;
static unsigned long traffic_rx;
static unsigned long traffic_tx;
static unsigned long traffic_retrans;
static char txpw_key[TXPW_KEY_MAX];

/* The watches run serially. Reuse the line and log buffers across watches
 * to keep both stack and resident data small on NOMMU. */
static char watch_line[WATCH_LINE_MAX];
static char ap_status[WATCH_LINE_MAX];
static char txpw_run[WATCH_LINE_MAX];
static char txpw_ifindex[WATCH_LINE_MAX];
static char log_buffer[WATCH_LOG_SIZE];

static bool is_file(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool is_dir(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool exists(const char *path)
{
	return access(path, F_OK) == 0;
}

static void trim(char *text)
{
	char *start = text;
	char *end;

	while (*start != '\0' && isspace((unsigned char)*start))
		start++;
	if (start != text)
		memmove(text, start, strlen(start) + 1);
	end = text + strlen(text);
	while (end != text && isspace((unsigned char)end[-1]))
		*--end = '\0';
}

static bool read_line(const char *path, char *buffer, size_t size)
{
	struct reader in;
	bool ok;

	if (size == 0)
		return false;
	buffer[0] = '\0';
	if (reader_open(&in, path))
		return false;
	ok = reader_line(buffer, size, &in) != NULL;
	reader_close(&in);
	if (!ok) {
		buffer[0] = '\0';
		return false;
	}
	trim(buffer);
	return true;
}

static void split_words(char *text, char **first, char **rest)
{
	char *cursor = text;

	while (*cursor != '\0' && !isspace((unsigned char)*cursor))
		cursor++;
	if (*cursor == '\0') {
		*first = text;
		*rest = cursor;
		return;
	}
	*cursor++ = '\0';
	while (*cursor != '\0' && isspace((unsigned char)*cursor))
		cursor++;
	*first = text;
	*rest = cursor;
}

static bool has_prefix(const char *text, const char *prefix)
{
	return strncmp(text, prefix, strlen(prefix)) == 0;
}

/* The watcher runs serially. Reuse the log buffer for procfs samples. */
static bool read_ulong_field(const char *text, unsigned int wanted,
			    unsigned long *value);

static bool read_wlan0_packets(unsigned long *rx_packets,
			       unsigned long *tx_packets)
{
	struct reader in;
	char *colon;

	if (reader_open(&in, NETDEV_PATH))
		return false;
	while (reader_line(log_buffer, sizeof(log_buffer), &in)) {
		colon = strchr(log_buffer, ':');
		if (!colon)
			continue;
		*colon = '\0';
		trim(log_buffer);
		if (strcmp(log_buffer, "wlan0") != 0)
			continue;
		if (read_ulong_field(colon + 1, 1, rx_packets) &&
		    read_ulong_field(colon + 1, 9, tx_packets)) {
			reader_close(&in);
			return true;
		}
		break;
	}
	reader_close(&in);
	return false;
}

static int word_index(const char *text, const char *wanted)
{
	const char *start;
	size_t wanted_len = strlen(wanted);
	int index = 0;

	while (*text != '\0') {
		while (isspace((unsigned char)*text))
			text++;
		if (*text == '\0')
			break;
		start = text;
		while (*text != '\0' && !isspace((unsigned char)*text))
			text++;
		if ((size_t)(text - start) == wanted_len &&
		    strncmp(start, wanted, wanted_len) == 0)
			return index;
		index++;
	}
	return -1;
}

static bool read_ulong_field(const char *text, unsigned int wanted,
			    unsigned long *value)
{
	char *end;

	while (*text != '\0') {
		while (isspace((unsigned char)*text))
			text++;
		if (*text == '\0')
			return false;
		if (wanted == 0) {
			*value = strtoul(text, &end, 10);
			return end != text && (*end == '\0' || isspace((unsigned char)*end));
		}
		while (*text != '\0' && !isspace((unsigned char)*text))
			text++;
		wanted--;
	}
	return false;
}

static bool read_tcp_retrans(unsigned long *retrans)
{
	struct reader in;
	int retrans_index = -1;

	if (reader_open(&in, SNMP_PATH))
		return false;
	while (reader_line(log_buffer, sizeof(log_buffer), &in)) {
		trim(log_buffer);
		if (!has_prefix(log_buffer, "Tcp:"))
			continue;
		if (retrans_index < 0) {
			retrans_index = word_index(log_buffer + strlen("Tcp:"),
						   "RetransSegs");
			continue;
		}
		if (read_ulong_field(log_buffer + strlen("Tcp:"),
				     (unsigned int)retrans_index, retrans)) {
			reader_close(&in);
			return true;
		}
		break;
	}
	reader_close(&in);
	return false;
}

static void traffic_watch(void)
{
	unsigned long rx_packets;
	unsigned long tx_packets;
	unsigned long retrans;

	if (!link_up || !read_wlan0_packets(&rx_packets, &tx_packets)) {
		traffic_valid = false;
		traffic_stall = 0;
		traffic_warned = false;
		return;
	}
	if (!traffic_valid) {
		traffic_stall = 0;
		traffic_warned = false;
		traffic_valid = true;
		traffic_rx = rx_packets;
		traffic_tx = tx_packets;
		return;
	}
	if (tx_packets > traffic_tx && rx_packets == traffic_rx &&
	    read_tcp_retrans(&retrans)) {
		if (traffic_stall == 0) {
			traffic_retrans = retrans;
			traffic_stall = 1;
		} else if (retrans > traffic_retrans) {
			if (traffic_stall < TRAFFIC_STALL_SAMPLES)
				traffic_stall++;
			traffic_retrans = retrans;
		} else {
			traffic_stall = 0;
			traffic_warned = false;
		}
		if (traffic_stall == TRAFFIC_STALL_SAMPLES && !traffic_warned) {
			/* RetransSegs is system-wide. Never restart a link on this alone. */
			(void)format_text(log_buffer, sizeof(log_buffer),
					  "C6 traffic watch: wlan0 TX advances without RX for three samples "
					  "(tx=%lu rx=%lu TCP retransmits=%lu)",
					  tx_packets, rx_packets, retrans);
			watch_log(log_buffer);
			traffic_warned = true;
		}
	} else {
		traffic_stall = 0;
		traffic_warned = false;
	}
	traffic_rx = rx_packets;
	traffic_tx = tx_packets;
}

static void netreq_consume(void)
{
	char *verb;
	char *args;
	if (!read_line(NETREQ_ACTIVE, watch_line, sizeof(watch_line)))
		watch_line[0] = '\0';
	/* Do not replay this action on the next daemon start. */
	if (unlink(NETREQ_ACTIVE))
		return;

	if (has_prefix(watch_line, "reload") ||
	    has_prefix(watch_line, "restart")) {
		watch_log("network request: restart");
		(void)network_request("restart", "");
		return;
	}
	if (!has_prefix(watch_line, "apply") &&
	    !has_prefix(watch_line, "start") &&
	    !has_prefix(watch_line, "stop")) {
		(void)format_text(log_buffer, sizeof(log_buffer),
				  "network request: ignoring unknown verb '%s'", watch_line);
		watch_log(log_buffer);
		return;
	}

	(void)format_text(log_buffer, sizeof(log_buffer), "network request: %s", watch_line);
	watch_log(log_buffer);
	split_words(watch_line, &verb, &args);
	(void)network_request(verb, args);
}

/* Claim the current request before reading it. Unlinking the public path
 * after a read could otherwise discard a replacement from another writer.
 * Recover a claim interrupted by a daemon restart. */
static void netreq_check(bool first)
{
	if (first && is_file(NETREQ_ACTIVE))
		netreq_consume();
	if (is_file(NETREQ_PATH) && !rename(NETREQ_PATH, NETREQ_ACTIVE))
		netreq_consume();
}

static void txpw_tick(bool sample)
{
	char *done;
	char *value;
	bool have_done = false;

	/* While down there is no retry key left to invalidate. Only a new
	 * success marker or a scheduled sample needs another sysfs read.
	 * Poll an active link during fallback even in a recovery hold. */
	if (!sample && !link_up) {
		have_done = is_file(TXPW_DONE_PATH);
		if (!have_done)
			return;
	}
	link_up = read_line(TXPW_OPERSTATE_PATH, watch_line, sizeof(watch_line)) &&
		  strcmp(watch_line, "up") == 0;
	if (link_up)
		return;
	txpw_key[0] = '\0';
	if ((!have_done && !is_file(TXPW_DONE_PATH)) ||
	    !read_line(TXPW_DONE_PATH, watch_line, sizeof(watch_line)))
		return;
	split_words(watch_line, &done, &value);
	if (strcmp(done, "-") == 0)
		return;
	(void)format_text(log_buffer, sizeof(log_buffer), "- %s\n", value);
	(void)write_text(TXPW_DONE_PATH, log_buffer);
}

static void ap_watch(uint64_t slot)
{
	struct reader in;

	ap_status[0] = '\0';
	if (is_file(C6_STATUS_PATH) && !reader_open(&in, C6_STATUS_PATH)) {
		while (reader_line(watch_line, sizeof(watch_line), &in)) {
			trim(watch_line);
			if (has_prefix(watch_line, "status=")) {
				(void)format_text(ap_status, sizeof(ap_status), "%s",
						  watch_line + strlen("status="));
				break;
			}
		}
		reader_close(&in);
	}
	if (strcmp(ap_status, "AP_FAILED") != 0) {
		if (ap_tries > 0) {
			(void)format_text(log_buffer, sizeof(log_buffer),
					  "SoftAP watch: network status is %s now",
					  *ap_status ? ap_status : "unknown");
			watch_log(log_buffer);
		}
		ap_miss = 0;
		ap_tries = 0;
		return;
	}
	if (++ap_miss < 2)
		return;
	ap_miss = 0;
	ap_tries++;
	/* Skip nine or 59 complete ten-second samples. */
	c6_resume = slot + (ap_tries <= 3 ? 10 : 60) * SAMPLE_MS;
	if (ap_tries == 4)
		watch_log("SoftAP: three restarts did not help; one attempt in ten minutes from now on");
	watch_log("SoftAP did not start (status=AP_FAILED); asking S40network to restart the network");
	(void)network_request("restart", "");
}

/* A SoftAP can finish beaconing before udhcpd has reclaimed UDP/67 after a
 * C6 recovery.  Do not restart anything for that: after two existing healthy
 * C6 samples ask S40network to check the same AP under its apply lock. */
static void ap_dhcp_watch(uint64_t slot)
{
	if (strcmp(ap_status, "AP_DHCP_FAILED") != 0) {
		ap_dhcp_miss = 0;
		ap_dhcp_retry = 0;
		return;
	}
	if (ap_dhcp_retry) {
		/* A request is async. Once its lock has come and gone, allow a
		 * later two-sample retry if DHCP remains unavailable. */
		if (slot < ap_dhcp_retry || is_dir(C6_NET_LOCK_PATH))
			return;
		ap_dhcp_retry = 0;
	}
	if (++ap_dhcp_miss < 2)
		return;
	ap_dhcp_miss = 0;
	ap_dhcp_retry = slot + 2 * SAMPLE_MS;
	watch_log("SoftAP DHCP is still unavailable; asking S40network to verify it");
	(void)network_request("apply", "ap_dhcp_status");
}

static void txpw_watch(uint64_t slot)
{
	char *done;
	char *applied;
	if (!link_up)
		return;
	txpw_run[0] = '\0';
	if (is_file(TXPW_RUN_PATH))
		(void)read_line(TXPW_RUN_PATH, txpw_run, sizeof(txpw_run));
	if (txpw_run[0] == '\0') {
		if (!is_file(TXPW_AUTO_PATH))
			return;
		(void)format_text(txpw_run, sizeof(txpw_run), "%s", "auto");
	}
	if (!read_line(TXPW_IFINDEX_PATH, txpw_ifindex, sizeof(txpw_ifindex)) ||
	    txpw_ifindex[0] == '\0')
		return;
	if (is_file(TXPW_DONE_PATH) &&
	    read_line(TXPW_DONE_PATH, watch_line, sizeof(watch_line))) {
		split_words(watch_line, &done, &applied);
		if (strcmp(done, txpw_ifindex) == 0 && strcmp(applied, txpw_run) == 0) {
			txpw_key[0] = '\0';
			return;
		}
	}
	(void)format_text(log_buffer, sizeof(log_buffer), "%s:%s",
			  txpw_ifindex, txpw_run);
	if (strcmp(log_buffer, txpw_key) != 0) {
		(void)format_text(txpw_key, sizeof(txpw_key), "%s", log_buffer);
		txpw_asks = 0;
		txpw_retry = 0;
	}
	if (slot < txpw_retry)
		return;
	if (txpw_asks >= 5)
		return;
	txpw_asks++;
	txpw_retry = slot + 3 * SAMPLE_MS;
	(void)format_text(log_buffer, sizeof(log_buffer),
			  "Wi-Fi link up (wlan0 ifindex %s); asking S40network for the TX power limit (%s dBm)",
			  txpw_ifindex, txpw_run);
	watch_log(log_buffer);
	if (txpw_asks == 5)
		watch_log("Wi-Fi TX power: the fifth request on this connection; no more until it changes");
	(void)network_request("apply", "wifi_txpower");
}

static void sta_watch(uint64_t slot)
{
	if (!is_file(STA_WAIT_PATH))
		return;
	if (!link_up) {
		sta_retry = 0;
		return;
	}
	if (slot < sta_retry)
		return;
	sta_retry = slot + 3 * SAMPLE_MS;
	(void)network_request("apply", "wifi_link");
}

static void c6_watch(uint64_t slot)
{
	if (slot < c6_resume)
		return;
	if (is_dir(C6_STOCK_LOCK_PATH) || is_dir(C6_NET_LOCK_PATH)) {
		traffic_valid = false;
		return;
	}
	if (!read_line(C6_OBS_PATH, watch_line, sizeof(watch_line))) {
		if (!exists(C6_OBS_PATH)) {
			traffic_valid = false;
			return;
		}
		(void)format_text(watch_line, sizeof(watch_line), "%s", "unreadable");
	}
	if (strcmp(watch_line, "status=ok") == 0) {
		if (c6_tries > 0)
			watch_log("C6 link answers again");
		c6_miss = 0;
		c6_tries = 0;
		traffic_watch();
		ap_watch(slot);
		ap_dhcp_watch(slot);
		txpw_watch(slot);
		sta_watch(slot);
		return;
	}
	traffic_valid = false;
	if (++c6_miss < 2)
		return;
	c6_miss = 0;
	c6_tries++;
	/* Skip nine or 59 complete ten-second samples. */
	c6_resume = slot + (c6_tries <= 3 ? 10 : 60) * SAMPLE_MS;
	if (c6_tries == 4)
		watch_log("C6 link: three re-inits did not help; one attempt in ten minutes from now on");
	(void)format_text(log_buffer, sizeof(log_buffer),
			  "C6 link is dead (%s); asking S40network to re-initialise it",
			  watch_line);
	watch_log(log_buffer);
	(void)network_request("apply", "c6link");
}

uint64_t network_step(uint64_t now_ms, unsigned flags)
{
	bool first = !sample_at;
	if (first)
		sample_at = now_ms + SAMPLE_MS;
	bool sample = now_ms >= sample_at;
	bool poll = (flags & NET_POLL) && now_ms >= poll_at;

	if (first || poll || sample || (flags & NET_REQUEST))
		netreq_check(first);
	if (first || poll || sample || (flags & NET_LINK))
		txpw_tick(sample || (flags & NET_LINK));

	/* Anchor to the previous deadline to avoid accumulating jitter. After
	 * a long worker, take only one fresh sample, never a burst of misses. */
	if (sample) {
		uint64_t slot = now_ms - sample_at >= SAMPLE_MS ? now_ms : sample_at;
		sample_at = slot + SAMPLE_MS;
		c6_watch(slot);
	}
	if (!(flags & NET_POLL))
		poll_at = 0;
	else if (poll)
		poll_at = (!poll_at || now_ms - poll_at >= FALLBACK_MS ?
			   now_ms : poll_at) + FALLBACK_MS;
	return poll_at && poll_at < sample_at ? poll_at : sample_at;
}
