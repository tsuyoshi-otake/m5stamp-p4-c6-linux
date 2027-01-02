// SPDX-License-Identifier: GPL-2.0-only
/* Read-only, serial-console diagnostics for Stamp #102. No packet capture. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef ROOT
#define ROOT ""
#endif
#define PARAM ROOT "/sys/module/esp32_sdio/parameters/"
#define PORT 5001

static long long ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(2);
	return 1000LL*t.tv_sec + t.tv_nsec/1000000;
}

static long long numeric(const char *path)
{
	FILE *f = fopen(path, "r");
	long long v = -1;
	if (f) {
		if (fscanf(f, "%lld", &v) != 1 || v < 0) v = -1;
		fclose(f);
	}
	return v;
}

static int state(const char *path, const char *a, const char *b)
{
	FILE *f = fopen(path, "r");
	char line[256];
	int v = -1;
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			if (!strcmp(line, a)) { v = 1; break; }
			if (!strcmp(line, b)) { v = 2; break; }
			v = 0;
		}
		fclose(f);
	}
	return v;
}

static long long irq(void)
{
	FILE *f = fopen(ROOT "/proc/interrupts", "r");
	char line[512];
	unsigned long long a, b;
	long long sum = -1;
	if (!f) return sum;
	while (fgets(line, sizeof(line), f))
		if (strstr(line, "dw-mci") && sscanf(line, "%*s %llu %llu", &a, &b) == 2) {
			if (sum < 0) sum = 0;
			sum += a+b;
		}
	fclose(f);
	return sum;
}

static void arp(void)
{
	FILE *f = fopen(ROOT "/proc/net/arp", "r");
	int complete = 0, pending = 0;
	char line[256], dev[16];
	unsigned flags;
	if (!f) { printf(",-1,-1"); return; }
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, "%*s %*s %x %*s %*s %15s", &flags, dev) == 2 &&
		    !strcmp(dev, "wlan0")) {
			if (flags & 2) complete++;
			else pending++;
		}
	fclose(f);
	printf(",%d,%d", complete, pending);
}

/* Only UDP service counts and established test-stream queue lengths. */
static void sockets(int tcp)
{
	FILE *f = fopen(tcp ? ROOT "/proc/net/tcp" : ROOT "/proc/net/udp", "r");
	char line[512];
	unsigned local, remote, state_code, tx, rx;
	int a = 0, b = 0;
	long long queued_tx = 0, queued_rx = 0;
	if (!f) { printf("%s", tcp ? ",-1,-1,-1" : ",-1,-1"); return; }
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%*s %*8x:%x %*8x:%x %x %x:%x",
			   &local, &remote, &state_code, &tx, &rx) != 5) continue;
		if (tcp) {
			if (state_code != 1 || (local != PORT && remote != PORT)) continue;
			++a;
			queued_tx += tx;
			queued_rx += rx;
		} else {
			if (local == 67) ++a;
			if (local == 68) ++b;
		}
	}
	fclose(f);
	if (tcp) printf(",%d,%lld,%lld", a, queued_tx, queued_rx);
	else printf(",%d,%d", a, b);
}

static void sample(int observe)
{
	const char *stats = ROOT "/sys/class/net/wlan0/statistics/";
	static const char *names[] = {
		"rx_packets", "tx_packets", "rx_bytes", "tx_bytes",
		"rx_errors", "tx_errors", "rx_dropped", "tx_dropped", NULL
	};
	long long start = ms();
	int link = state(ROOT "/sys/class/net/wlan0/operstate", "up\n", "down\n");
	int published = state(ROOT "/run/status.txt", "status=AP_ACTIVE\n", "status=CONNECTED\n");
	printf("%lld,%d,%d", start, link, published);
	for (int i = 0; names[i]; ++i) {
		char path[sizeof(ROOT)+96];
		snprintf(path, sizeof(path), "%s%s", stats, names[i]);
		printf(",%lld", numeric(path));
	}
	printf(",%lld,%lld,%lld", irq(), numeric(PARAM "clockspeed"), numeric(PARAM "es_duplex_reads"));
	printf(",%lld,%lld,%lld", numeric(PARAM "es_tx_waits"), numeric(PARAM "es_tx_read_errors"),
	       numeric(PARAM "es_tx_no_credit"));
	arp();
	sockets(0);
	sockets(1);
	/* Optional CMD52 probe: never mistake a responsive register for data progress. */
	int obs = observe ? state(ROOT "/proc/esp32_sdio_h2c_obs", "status=ok\n", "status=no_func\n") : -1;
	printf(",%d,%lld\n", obs, ms());
	fflush(stdout);
}

int main(int argc, char **argv)
{
	if (argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "--cmd52"))) return 2;
	char *end;
	long seconds = strtol(argv[1], &end, 10);
	if (*end || seconds < 0 || seconds > 300 || end == argv[1]) return 2;
	puts("ms,link,status,rx_packets,tx_packets,rx_bytes,tx_bytes,rx_errors,tx_errors,"
	     "rx_dropped,tx_dropped,mmc_irq,mhz,duplex_reads,tx_waits,token_errors,tx_no_credit,arp_ok,arp_pending,udp67,udp68,"
	     "streams,tx_queue,rx_queue,cmd52,end_ms");
	long long start = ms();
	for (int n = 0; n <= seconds; ++n) {
		long long left;
		while ((left = start + 1000LL*n - ms()) > 0)
			usleep(left > 500 ? 500000 : left*1000);
		sample(argc == 3 && (!n || n == seconds));
	}
	return 0;
}
