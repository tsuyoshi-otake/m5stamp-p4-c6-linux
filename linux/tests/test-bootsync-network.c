/* SPDX-License-Identifier: GPL-2.0-only */
/* Host test: compile network.c with -DROOT=\".bootsync-network-test\". */
#include "../buildroot-external/package/bootsyncd/src/network.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ".bootsync-network-test"
#endif

#define MAX_REQUESTS 32

struct request {
	char verb[32];
	char args[128];
};

static struct request requests[MAX_REQUESTS];
static unsigned int request_count;

int network_request(const char *verb, const char *args)
{
	if (request_count >= MAX_REQUESTS)
		return -1;
	(void)snprintf(requests[request_count].verb,
		       sizeof(requests[request_count].verb), "%s", verb);
	(void)snprintf(requests[request_count].args,
		       sizeof(requests[request_count].args), "%s", args);
	request_count++;
	return 0;
}

static void fail(const char *message)
{
	fprintf(stderr, "FAIL: %s\n", message);
	exit(1);
}

static void make_dir(const char *path)
{
	if (mkdir(path, 0700) != 0 && errno != EEXIST)
		fail(path);
}

static void write_text(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	size_t len = strlen(text);

	if (fd < 0 || write(fd, text, len) != (ssize_t)len)
		fail(path);
	if (close(fd) != 0)
		fail(path);
}

static void expect_request(unsigned int index, const char *verb, const char *args)
{
	if (index >= request_count || strcmp(requests[index].verb, verb) != 0 ||
	    strcmp(requests[index].args, args) != 0)
		fail("unexpected network request");
}

static void expect_text(const char *path, const char *expected)
{
	char actual[128];
	int fd = open(path, O_RDONLY);
	ssize_t got;

	if (fd < 0)
		fail(path);
	got = read(fd, actual, sizeof(actual) - 1);
	if (got < 0)
		fail(path);
	actual[got] = '\0';
	if (close(fd) != 0 || strcmp(actual, expected) != 0)
		fail("unexpected file contents");
}

/* Cross a 32-bit millisecond wrap while testing the one-second fallback. */
static uint64_t now = UINT32_MAX - 1500;

static void tick(void)
{
	now += 1000;
	if (network_step(now, NET_POLL) != now + 1000)
		fail("unexpected fallback deadline");
}

static void ticks(unsigned int count)
{
	while (count-- > 0)
		tick();
}

static int capture_logs(const char *path)
{
	int fd;

	fflush(stdout);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		fail(path);
	return fd;
}

static void expect_log_count(const char *path, const char *needle,
			     unsigned int expected)
{
	char line[512];
	FILE *file;
	unsigned int count = 0;

	file = fopen(path, "r");
	if (!file)
		fail(path);
	while (fgets(line, sizeof(line), file)) {
		if (strstr(line, needle))
			count++;
	}
	fclose(file);
	if (count != expected)
		fail("unexpected traffic-watch log count");
}

static void traffic(unsigned int rx, unsigned int tx, unsigned int retries)
{
	char line[256];

	snprintf(line, sizeof(line), "  wlan0: 900 %u 0 0 0 0 0 0 1000 %u 0 0 0 0 0 0\n", rx, tx);
	write_text(ROOT "/proc/net/dev", line);
	snprintf(line, sizeof(line), "Ip: InReceives\nIp: 999\n"
		 "Tcp: MaxConn InSegs OutSegs RetransSegs InErrs\n"
		 "Tcp: -1 %u %u %u 0\n", rx, tx, retries);
	write_text(ROOT "/proc/net/snmp", line);
	ticks(10);
}

static void traffic_test(void)
{
	const char *path = ROOT "/run/traffic.log";
	int saved = dup(STDOUT_FILENO);
	unsigned int i;

	unlink(ROOT "/run/.sta-wait");
	write_text(ROOT "/run/wifi-txpower.done", "5 11\n");
	write_text(ROOT "/sys/class/net/wlan0/operstate", "up\n");
	int fd = capture_logs(path);
	if (saved < 0 || dup2(fd, STDOUT_FILENO) < 0)
		fail("capture logs");
	close(fd);
	traffic(10, 10, 0);
	ticks(40); /* Idle. */
	for (i = 1; i <= 4; i++)
		traffic(10, 10 + i, 0); /* One-way UDP. */
	traffic(10, 15, 1);
	traffic(10, 16, 2);
	fflush(stdout);
	expect_log_count(path, "C6 traffic watch", 0);
	for (i = 3; i <= 7; i++)
		traffic(10, 14 + i, i);
	fflush(stdout);
	expect_log_count(path, "C6 traffic watch", 1);
	expect_log_count(path, "(tx=17 rx=10 TCP retransmits=3)", 1);
	traffic(11, 22, 7); /* RX progress re-arms the warning. */
	for (i = 1; i <= 4; i++)
		traffic(11, 22 + i, 7 + i);
	fflush(stdout);
	if (dup2(saved, STDOUT_FILENO) < 0)
		fail("restore logs");
	close(saved);
	expect_log_count(path, "C6 traffic watch", 2);
	if (request_count != 7)
		fail("traffic watch requested a network action");
}

/* Called immediately after a sample. Real notifications must not advance
 * the health clock, even while a request and a link change coincide. */
static void event_test(void)
{
	const unsigned both = NET_LINK | NET_REQUEST;
	const char *req = ROOT "/run/.es-netreq";
	const char *tmp = ROOT "/run/.tmp";
	const char *done = ROOT "/run/wifi-txpower.done";
	const char *state = ROOT "/sys/class/net/wlan0/operstate";
	unsigned at = request_count;

	if (network_step(now, 0) != now + 10000)
		fail("polling did not stop");
	write_text(tmp, "stop\n");
	if (rename(tmp, req))
		fail("publish by rename");
	write_text(done, "5 11\n");
	write_text(state, "down\n");
	if (network_step(now + 1, both) != now + 10000)
		fail("event moved deadline");
	expect_text(done, "- 11\n");
	expect_request(at++, "stop", "");
	write_text(state, "up\n");
	for (unsigned i = 2; i < 10000; i += 13) {
		if (network_step(now + i, both) != now + 10000)
			fail("notification storm moved deadline");
	}
	if (request_count != at)
		fail("early or repeated action on notification");
	/* No notification. The ten-second reconciliation also picks up
	 * a renamed request, while the healthy sample sees a reconnect. */
	write_text(tmp, "apply wifi_link\n");
	if (rename(tmp, req))
		fail("publish without notification");
	now += 10000;
	if (network_step(now + 3, 0) != now + 10000)
		fail("late wake shifted future samples");
	expect_request(at++, "apply", "wifi_link");
	expect_request(at++, "apply", "wifi_txpower");
	for (unsigned i = 100; i < 30000; i += 100)
		network_step(now + i, both);
	if (request_count != at)
		fail("early TX-power retry");
	now += 30000;
	network_step(now, both);
	expect_request(at++, "apply", "wifi_txpower");

	/* One delayed callback cannot synthesize two C6 misses. Subsequent
	 * retries require two real samples beyond the 9/59-slot hold. */
	write_text(ROOT "/proc/esp32_sdio_h2c_obs", "status=bad\n");
	now += 45000;
	if (network_step(now, 0) != now + 10000 || request_count != at)
		fail("late tick counted stale health samples");
	for (unsigned retry = 0; retry < 5; retry++) {
		unsigned delay = retry == 0 ? 10000 : retry < 4 ? 110000 : 610000;
		for (unsigned i = 0; i < delay; i += 500)
			network_step(now + i, both);
		if (request_count != at)
			fail("C6 hold shortened by events");
		now += delay;
		if (network_step(now, both) != now + 10000)
			fail("C6 monitoring starved by events");
		expect_request(at++, "apply", "c6link");
	}
	if (request_count != at)
		fail("unexpected extra recovery");

	/* Loss of either event source immediately restores polling. */
	if (network_step(now + 17, NET_POLL) != now + 1017)
		fail("fallback did not restart");
	write_text(req, "reload\n");
	if (network_step(now + 1016, NET_POLL) != now + 1017 || request_count != at)
		fail("poll before deadline");
	if (network_step(now + 1018, NET_POLL) != now + 2017)
		fail("fallback drift");
	expect_request(at, "restart", "");
}

int main(void)
{
	char path[256];

	make_dir(ROOT);
	(void)snprintf(path, sizeof(path), "%s/run", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/proc", ROOT); make_dir(path);
	make_dir(ROOT "/proc/net");
	(void)snprintf(path, sizeof(path), "%s/sys", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys/class", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys/class/net", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys/class/net/wlan0", ROOT); make_dir(path);

	(void)snprintf(path, sizeof(path), "%s/run/.es-netreq", ROOT);
	/* A crash between claim and read can leave a second request queued. */
	write_text(ROOT "/run/.es-netreq.active", "stop\n");
	write_text(path, "start\n");
	if (network_step(now, NET_POLL) != now + 1000)
		fail("initial fallback deadline");
	expect_request(0, "stop", "");
	expect_request(1, "start", "");
	if (request_count != 2 || !access(path, F_OK) ||
	    !access(ROOT "/run/.es-netreq.active", F_OK))
		fail("queued request replay");
	request_count = 0;
	write_text(path, "unknown value\n");
	tick();
	if (request_count != 0 || access(path, F_OK) == 0)
		fail("unknown request was not discarded");
	write_text(path, "apply wifi_txpower\n");
	tick();
	expect_request(0, "apply", "wifi_txpower");
	write_text(path, "reload ignored\n");
	tick();
	expect_request(1, "restart", "");

	(void)snprintf(path, sizeof(path), "%s/proc/esp32_sdio_h2c_obs", ROOT);
	ticks(20); /* An absent C6 observation file is not a failed sample. */
	write_text(path, "status=bad\n");
	make_dir(ROOT "/run/.netapply.lock");
	ticks(20);
	if (rmdir(ROOT "/run/.netapply.lock") || request_count != 2)
		fail("recovery while absent or locked");
	ticks(17); /* Complete the two ten-second miss samples. */
	expect_request(2, "apply", "c6link");

	(void)snprintf(path, sizeof(path), "%s/run/status.txt", ROOT);
	write_text(path, "wifi_mode=ap\nstatus=AP_FAILED\n");
	(void)snprintf(path, sizeof(path), "%s/proc/esp32_sdio_h2c_obs", ROOT);
	write_text(path, "status=ok\n");
	/* A success written while still down must be invalidated within one
	 * tick even while C6 recovery is on hold. */
	tick();
	write_text(ROOT "/run/wifi-txpower.done", "5 11\n");
	tick();
	expect_text(ROOT "/run/wifi-txpower.done", "- 11\n");
	if (unlink(ROOT "/run/wifi-txpower.done"))
		fail("remove marker during recovery");
	ticks(107);
	if (request_count != 3)
		fail("early recovery during hold");
	tick(); /* Nine hold samples, then two healthy AP samples. */
	expect_request(3, "restart", "");

	/* A DHCP-only AP failure is checked after two healthy C6 samples. It does
	 * not restart the AP/C6 and a later status change clears the pending bit. */
	(void)snprintf(path, sizeof(path), "%s/run/status.txt", ROOT);
	write_text(path, "status=AP_DHCP_FAILED\nwifi_mode=ap\n");
	ticks(110);
	expect_request(4, "apply", "ap_dhcp_status");
	write_text(path, "status=CONNECTED\n");
	ticks(10);

	(void)snprintf(path, sizeof(path), "%s/run/status.txt", ROOT);
	write_text(path, "status=CONNECTED\n");
	(void)snprintf(path, sizeof(path), "%s/run/wifi-txpower", ROOT);
	write_text(path, "11\n");
	(void)snprintf(path, sizeof(path), "%s/sys/class/net/wlan0/operstate", ROOT);
	write_text(path, "up\n");
	(void)snprintf(path, sizeof(path), "%s/sys/class/net/wlan0/ifindex", ROOT);
	write_text(path, "5\n");
	(void)snprintf(path, sizeof(path), "%s/run/wifi-txpower.done", ROOT);
	write_text(path, "- 11\n");
	ticks(10); /* One healthy TX-power sample. */
	expect_request(5, "apply", "wifi_txpower");

	(void)snprintf(path, sizeof(path), "%s/run/wifi-txpower.done", ROOT);
	write_text(path, "5 11\n");
	(void)snprintf(path, sizeof(path), "%s/run/.sta-wait", ROOT);
	write_text(path, "\n");
	ticks(10);
	expect_request(6, "apply", "wifi_link");

	(void)snprintf(path, sizeof(path), "%s/sys/class/net/wlan0/operstate", ROOT);
	write_text(path, "down\n");
	tick();
	(void)snprintf(path, sizeof(path), "%s/run/wifi-txpower.done", ROOT);
	expect_text(path, "- 11\n");

	traffic_test();
	/* A single missing operstate sample must invalidate the previous
	 * success. Reconnecting with the same ifindex still needs a request. */
	write_text(ROOT "/run/wifi-txpower.done", "5 11\n");
	if (unlink(ROOT "/sys/class/net/wlan0/operstate"))
		fail("remove operstate");
	tick();
	expect_text(ROOT "/run/wifi-txpower.done", "- 11\n");
	write_text(ROOT "/sys/class/net/wlan0/operstate", "up\n");
	ticks(8); /* Two single-tick disconnects since the last multiple of ten. */
	expect_request(7, "apply", "wifi_txpower");
	if (request_count != 8)
		fail("unexpected reconnect request count");

	/* No marker yet. A one-second loss must clear the pending retry delay,
	 * and the next ten-second sample must notice the reconnect. */
	if (unlink(ROOT "/run/wifi-txpower.done"))
		fail("remove marker before retry");
	write_text(ROOT "/sys/class/net/wlan0/operstate", "down\n");
	tick();
	write_text(ROOT "/sys/class/net/wlan0/operstate", "up\n");
	ticks(8);
	if (request_count != 8)
		fail("early TX power retry");
	tick();
	expect_request(8, "apply", "wifi_txpower");
	if (request_count != 9)
		fail("unexpected TX power retry count");
	event_test();
	puts("PASS: bootsync network watches, deadlines and fallback");
	return 0;
}
