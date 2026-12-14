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

static void ticks(unsigned int count)
{
	while (count-- > 0)
		network_tick();
}

int main(void)
{
	char path[256];

	make_dir(ROOT);
	(void)snprintf(path, sizeof(path), "%s/run", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/proc", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys/class", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys/class/net", ROOT); make_dir(path);
	(void)snprintf(path, sizeof(path), "%s/sys/class/net/wlan0", ROOT); make_dir(path);

	(void)snprintf(path, sizeof(path), "%s/run/.es-netreq", ROOT);
	write_text(path, "unknown value\n");
	network_tick();
	if (request_count != 0 || access(path, F_OK) == 0)
		fail("unknown request was not discarded");
	write_text(path, "apply wifi_txpower\n");
	network_tick();
	expect_request(0, "apply", "wifi_txpower");
	write_text(path, "reload ignored\n");
	network_tick();
	expect_request(1, "restart", "");

	(void)snprintf(path, sizeof(path), "%s/proc/esp32_sdio_h2c_obs", ROOT);
	write_text(path, "status=bad\n");
	ticks(17); /* Complete the two ten-second miss samples. */
	expect_request(2, "apply", "c6link");

	(void)snprintf(path, sizeof(path), "%s/run/status.txt", ROOT);
	write_text(path, "status=AP_FAILED\n");
	(void)snprintf(path, sizeof(path), "%s/proc/esp32_sdio_h2c_obs", ROOT);
	write_text(path, "status=ok\n");
	ticks(110); /* Nine hold samples, then two healthy AP samples. */
	expect_request(3, "restart", "");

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
	ticks(100); /* Nine AP hold samples, then a healthy TX-power sample. */
	expect_request(4, "apply", "wifi_txpower");

	(void)snprintf(path, sizeof(path), "%s/run/wifi-txpower.done", ROOT);
	write_text(path, "5 11\n");
	(void)snprintf(path, sizeof(path), "%s/run/.sta-wait", ROOT);
	write_text(path, "\n");
	ticks(10);
	expect_request(5, "apply", "wifi_link");

	(void)snprintf(path, sizeof(path), "%s/sys/class/net/wlan0/operstate", ROOT);
	write_text(path, "down\n");
	network_tick();
	(void)snprintf(path, sizeof(path), "%s/run/wifi-txpower.done", ROOT);
	expect_text(path, "- 11\n");

	puts("PASS: bootsync network watches");
	return 0;
}
