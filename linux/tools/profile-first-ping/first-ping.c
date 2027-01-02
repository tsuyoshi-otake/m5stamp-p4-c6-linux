// SPDX-License-Identifier: GPL-2.0-only
/* Stamp #96. Run on the STA serial console before a controlled lab join.
 * The only possible destination is the lab AP, after confirming its route. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ""
#endif
#ifndef GAP_MS
#define GAP_MS 2000
#endif
#define GATEWAY "192.168.4.1"

static long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(2);
	return t.tv_sec*1000LL + t.tv_nsec/1000000;
}

static int connected(void)
{
	FILE *f = fopen(ROOT "/run/status.txt", "r");
	if (!f) return 0;
	int sta = 0, up = 0, gateway = 0;
	char line[512];
	while (fgets(line, sizeof(line), f)) {
		if (!strcmp(line, "wifi_mode=sta\n")) sta = 1;
		if (!strcmp(line, "status=CONNECTED\n")) up = 1;
		if (!strcmp(line, "gateway=" GATEWAY "\n")) gateway = 1;
	}
	fclose(f);
	return sta && up ? (gateway ? 1 : -1) : 0;
}

/* Only count a fresh transition. If already associated, ask the operator
 * to start the tool earlier instead of labelling a later ping as first. */
static long long wait_lease(void)
{
	int fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (fd < 0 || inotify_add_watch(fd, ROOT "/run", IN_CLOSE_WRITE | IN_MOVED_TO) < 0)
		exit(2);
	if (connected()) { puts("already_connected"); exit(2); }
	long long begin = now();
	printf("armed_ms=%lld\n", begin);
	fflush(stdout);
	for (;;) {
		long long left = begin + 180000 - now();
		if (left <= 0) { puts("lease_timeout"); exit(2); }
		struct pollfd watch = {.fd = fd, .events = POLLIN};
		int rc = poll(&watch, 1, (int)left);
		if (rc < 0 && errno == EINTR) continue;
		if (rc < 0 || (watch.revents & (POLLERR | POLLHUP | POLLNVAL))) exit(2);
		if (!rc) continue;
		char events[2048];
		if (read(fd, events, sizeof(events)) < 0 && errno != EAGAIN && errno != EINTR) exit(2);
		int status = connected();
		if (status < 0) { puts("unexpected_gateway"); exit(2); }
		if (status) {
			long long timestamp = now();
			close(fd);
			return timestamp;
		}
	}
}

static int route(void)
{
	FILE *f = fopen(ROOT "/proc/net/route", "r");
	if (!f) return -1;
	char line[512], device[16];
	unsigned dst, gw, flags, mask;
	int match = 0;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%15s %x %x %x %*s %*s %*s %x",
			   device, &dst, &gw, &flags, &mask) == 5 &&
		    !strcmp(device, "wlan0") && !dst && !mask && (flags & 3) == 3 &&
		    gw == inet_addr(GATEWAY)) match = 1;
	}
	fclose(f);
	return match;
}

static int arp(void)
{
	FILE *f = fopen(ROOT "/proc/net/arp", "r");
	if (!f) return -1;
	char line[256], device[16], ip[16];
	unsigned flags;
	int result = 0;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%15s %*s %x %*s %*s %15s", ip, &flags, device) == 3 &&
		    !strcmp(ip, GATEWAY) && !strcmp(device, "wlan0"))
			result = (flags & 2) ? 2 : 1;
	}
	fclose(f);
	return result;
}

static int c6_status(void)
{
	FILE *f = fopen(ROOT "/proc/esp32_sdio_h2c_obs", "r");
	if (!f) return -1;
	char line[128];
	int ok = fgets(line, sizeof(line), f) && !strcmp(line, "status=ok\n");
	fclose(f);
	return ok;
}

/* Linux's global OutEchos counter distinguishes an unsent ping from a
 * nonreply on a quiet lab STA. Do not report a local launch error as loss. */
static long long echos(void)
{
	FILE *f = fopen(ROOT "/proc/net/snmp", "r");
	if (!f) return -1;
	char line[1024];
	int field = -1;
	long long count = -1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "Icmp: ", 6)) continue;
		char *save;
		int n = 0;
		for (char *p = strtok_r(line+6, " \t\n", &save); p; p = strtok_r(NULL, " \t\n", &save)) {
			if (!strcmp(p, "OutEchos")) field = n;
			else if (n == field && strspn(p, "0123456789") == strlen(p))
				count = strtoll(p, NULL, 10);
			++n;
		}
	}
	fclose(f);
	return count;
}

static int ping_once(void)
{
	int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
	if (null < 0) return -1;
	char *args[] = {"ping", GATEWAY, NULL};
	char *env[] = {"PATH=/bin:/usr/bin", NULL};
	pid_t pid = vfork();
	if (!pid) {
		if (dup2(null, 1) < 0 || dup2(null, 2) < 0) _exit(127);
		execve(ROOT "/bin/ping", args, env);
		_exit(127);
	}
	close(null);
	if (pid < 0) return -1;
	long long stop = now() + 6500;
	for (;;) {
		int status;
		pid_t done = waitpid(pid, &status, WNOHANG);
		if (done == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		if (done < 0 && errno != EINTR) return -1;
		if (now() >= stop) {
			kill(pid, SIGKILL);
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
			return -1;
		}
		usleep(10000);
	}
}

int main(int argc, char **argv)
{
	if (argc > 2 || (argc == 2 && strcmp(argv[1], "--cmd52"))) return 2;
	long long lease = wait_lease(), first = -1;
	int initial_route = route(), initial_arp = arp();
	printf("lease_ms=%lld route=%d arp=%d\n", lease, initial_route, initial_arp);
	int run = 0, longest = 0, bad = 0, unknown = 0;
	for (int i = 1; i <= 5; ++i) {
		if (i > 1 && poll(NULL, 0, GAP_MS) < 0) return 2;
		if (connected() != 1 || route() != 1) { puts("lease_or_route_missing"); return 2; }
		int before = arp();
		long long sent = echos(), start = now();
		int rc = ping_once();
		long long end = now(), after = echos();
		int final_arp = arp(), final_route = route();
		int c6 = argc == 2 ? c6_status() : -1;
		long long delta = sent >= 0 && after >= sent ? after-sent : -1;
		printf("try=%d start_ms=%lld end_ms=%lld rc=%d echo_delta=%lld "
		       "arp_pre=%d arp_post=%d route_post=%d cmd52=%d\n",
		       i, start, end, rc, delta, before, final_arp, final_route, c6);
		fflush(stdout);
		if (final_route != 1 || connected() != 1) { puts("lease_or_route_missing"); return 2; }
		if (rc == 0) {
			if (first < 0) first = end - lease;
			run = 0;
		} else if (rc == 1 && delta == 1) {
			++run;
			++bad;
			if (run > longest) longest = run;
		} else {
			++unknown;
			run = 0;
		}
	}
	printf("first_reply_ms=%lld nonreply=%d max_run=%d uncertain=%d\n",
	       first, bad, longest, unknown);
	return unknown ? 2 : bad ? 1 : 0;
}
