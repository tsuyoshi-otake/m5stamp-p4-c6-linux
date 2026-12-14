// SPDX-License-Identifier: GPL-2.0-only
/*
 * Network watches for bootsyncd.
 *
 * This deliberately performs no shell execution and allocates no heap.  The
 * daemon supplies network_request(), which may queue the requested S40network
 * action without making this once-per-second path block.
 */
#include "network.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ""
#endif

#define NETREQ_PATH ROOT "/run/.es-netreq"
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

#define WATCH_LINE_MAX 128
#define TXPW_KEY_MAX (WATCH_LINE_MAX * 2 + 1)

/* Implemented by the bootsyncd owner.  args is space-separated or empty. */
extern int network_request(const char *verb, const char *args);

static unsigned int c6_ticks;
static unsigned int c6_miss;
static unsigned int c6_hold;
static unsigned int c6_tries;
static unsigned int ap_miss;
static unsigned int ap_tries;
static unsigned int txpw_asks;
static unsigned int txpw_wait;
static unsigned int sta_wait;
static char txpw_key[TXPW_KEY_MAX];

/* Static buffers keep the tick path's stack use negligible on NOMMU. */
static char request_line[WATCH_LINE_MAX];
static char c6_line[WATCH_LINE_MAX];
static char status_line[WATCH_LINE_MAX];
static char txpw_run[WATCH_LINE_MAX];
static char txpw_done[WATCH_LINE_MAX];
static char txpw_applied[WATCH_LINE_MAX];
static char txpw_state[WATCH_LINE_MAX];
static char txpw_ifindex[WATCH_LINE_MAX];
static char txpw_key_next[TXPW_KEY_MAX];
static char log_buffer[WATCH_LINE_MAX * 3];

static void log_line(const char *message)
{
	printf("[bootsync] %s\n", message);
}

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
	FILE *file;

	if (size == 0)
		return false;
	buffer[0] = '\0';
	file = fopen(path, "r");
	if (!file)
		return false;
	if (!fgets(buffer, (int)size, file)) {
		fclose(file);
		return false;
	}
	fclose(file);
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

static void netreq_check(void)
{
	char *verb;
	char *args;
	if (!is_file(NETREQ_PATH))
		return;
	if (!read_line(NETREQ_PATH, request_line, sizeof(request_line)))
		request_line[0] = '\0';
	/* The shell removes the request even when its read fails. */
	unlink(NETREQ_PATH);

	if (has_prefix(request_line, "reload") ||
	    has_prefix(request_line, "restart")) {
		log_line("network request: restart");
		(void)network_request("restart", "");
		return;
	}
	if (!has_prefix(request_line, "apply") &&
	    !has_prefix(request_line, "start") &&
	    !has_prefix(request_line, "stop")) {
		(void)snprintf(log_buffer, sizeof(log_buffer),
			       "network request: ignoring unknown verb '%s'", request_line);
		log_line(log_buffer);
		return;
	}

	(void)snprintf(log_buffer, sizeof(log_buffer), "network request: %s", request_line);
	log_line(log_buffer);
	split_words(request_line, &verb, &args);
	(void)network_request(verb, args);
}

static void txpw_tick(void)
{
	char *done;
	char *value;
	FILE *file;

	(void)read_line(TXPW_OPERSTATE_PATH, txpw_state, sizeof(txpw_state));
	if (strcmp(txpw_state, "up") == 0)
		return;
	txpw_key[0] = '\0';
	if (!is_file(TXPW_DONE_PATH) ||
	    !read_line(TXPW_DONE_PATH, txpw_done, sizeof(txpw_done)))
		return;
	split_words(txpw_done, &done, &value);
	if (strcmp(done, "-") == 0)
		return;
	file = fopen(TXPW_DONE_PATH, "w");
	if (file) {
		(void)fprintf(file, "- %s\n", value);
		fclose(file);
	}
}

static void ap_watch(void)
{
	FILE *file;
	const char *status = "";
	if (is_file(C6_STATUS_PATH)) {
		file = fopen(C6_STATUS_PATH, "r");
		if (file) {
			while (fgets(status_line, sizeof(status_line), file)) {
				trim(status_line);
				if (has_prefix(status_line, "status=")) {
					status = status_line + strlen("status=");
					break;
				}
			}
			fclose(file);
		}
	}
	if (strcmp(status, "AP_FAILED") != 0) {
		if (ap_tries > 0) {
			(void)snprintf(log_buffer, sizeof(log_buffer),
				       "SoftAP watch: network status is %s now",
				       *status ? status : "unknown");
			log_line(log_buffer);
		}
		ap_miss = 0;
		ap_tries = 0;
		return;
	}
	if (++ap_miss < 2)
		return;
	ap_miss = 0;
	ap_tries++;
	if (ap_tries <= 3)
		c6_hold = 9;
	else {
		c6_hold = 59;
		if (ap_tries == 4)
			log_line("SoftAP: three restarts did not help; one attempt in ten minutes from now on");
	}
	log_line("SoftAP did not start (status=AP_FAILED); asking S40network to restart the network");
	(void)network_request("restart", "");
}

static void txpw_watch(void)
{
	char *done;
	char *applied;
	txpw_run[0] = '\0';
	if (is_file(TXPW_RUN_PATH))
		(void)read_line(TXPW_RUN_PATH, txpw_run, sizeof(txpw_run));
	if (txpw_run[0] == '\0') {
		if (!is_file(TXPW_AUTO_PATH))
			return;
		(void)snprintf(txpw_run, sizeof(txpw_run), "%s", "auto");
	}
	(void)read_line(TXPW_OPERSTATE_PATH, txpw_state, sizeof(txpw_state));
	if (strcmp(txpw_state, "up") != 0)
		return;
	if (!read_line(TXPW_IFINDEX_PATH, txpw_ifindex, sizeof(txpw_ifindex)) ||
	    txpw_ifindex[0] == '\0')
		return;
	txpw_done[0] = '\0';
	txpw_applied[0] = '\0';
	if (is_file(TXPW_DONE_PATH) &&
	    read_line(TXPW_DONE_PATH, txpw_done, sizeof(txpw_done)))
		split_words(txpw_done, &done, &applied);
	else {
		done = txpw_done;
		applied = txpw_applied;
	}
	if (strcmp(done, txpw_ifindex) == 0 && strcmp(applied, txpw_run) == 0) {
		txpw_key[0] = '\0';
		return;
	}
	(void)snprintf(txpw_key_next, sizeof(txpw_key_next), "%s:%s",
		       txpw_ifindex, txpw_run);
	if (strcmp(txpw_key_next, txpw_key) != 0) {
		(void)snprintf(txpw_key, sizeof(txpw_key), "%s", txpw_key_next);
		txpw_asks = 0;
		txpw_wait = 0;
	}
	if (txpw_wait > 0) {
		txpw_wait--;
		return;
	}
	if (txpw_asks >= 5)
		return;
	txpw_asks++;
	txpw_wait = 2;
	(void)snprintf(log_buffer, sizeof(log_buffer),
		       "Wi-Fi link up (wlan0 ifindex %s); asking S40network for the TX power limit (%s dBm)",
		       txpw_ifindex, txpw_run);
	log_line(log_buffer);
	if (txpw_asks == 5)
		log_line("Wi-Fi TX power: the fifth request on this connection; no more until it changes");
	(void)network_request("apply", "wifi_txpower");
}

static void sta_watch(void)
{
	if (!is_file(STA_WAIT_PATH))
		return;
	(void)read_line(TXPW_OPERSTATE_PATH, txpw_state, sizeof(txpw_state));
	if (strcmp(txpw_state, "up") != 0) {
		sta_wait = 0;
		return;
	}
	if (sta_wait > 0) {
		sta_wait--;
		return;
	}
	sta_wait = 2;
	(void)network_request("apply", "wifi_link");
}

static void c6_watch(void)
{
	txpw_tick();
	if (++c6_ticks < 10)
		return;
	c6_ticks = 0;
	if (c6_hold > 0) {
		c6_hold--;
		return;
	}
	if (!exists(C6_OBS_PATH) || is_dir(C6_STOCK_LOCK_PATH) ||
	    is_dir(C6_NET_LOCK_PATH))
		return;
	if (!read_line(C6_OBS_PATH, c6_line, sizeof(c6_line)))
		(void)snprintf(c6_line, sizeof(c6_line), "%s", "unreadable");
	if (strcmp(c6_line, "status=ok") == 0) {
		if (c6_tries > 0)
			log_line("C6 link answers again");
		c6_miss = 0;
		c6_tries = 0;
		ap_watch();
		txpw_watch();
		sta_watch();
		return;
	}
	if (++c6_miss < 2)
		return;
	c6_miss = 0;
	c6_tries++;
	if (c6_tries <= 3)
		c6_hold = 9;
	else {
		c6_hold = 59;
		if (c6_tries == 4)
			log_line("C6 link: three re-inits did not help; one attempt in ten minutes from now on");
	}
	(void)snprintf(log_buffer, sizeof(log_buffer),
		       "C6 link is dead (%s); asking S40network to re-initialise it",
		       c6_line);
	log_line(log_buffer);
	(void)network_request("apply", "c6link");
}

void network_tick(void)
{
	netreq_check();
	c6_watch();
}
