// SPDX-License-Identifier: GPL-2.0-only
/* Count calls at the daemon boundary without ptrace or real-time sleeps. */
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>

static unsigned int waits, counter_stats, counter_opens, link_opens, udc_opens;
static void count_stat(const char *path);
static void count_open(const char *path);

#define ROOT "idle"
#define main supervisor_main
#define waitpid(...) (++waits, waitpid(__VA_ARGS__))
#define stat(path, st) (count_stat(path), stat(path, st))
#define fopen(path, mode) (count_open(path), fopen(path, mode))
#define open(path, ...) (count_open(path), open(path, __VA_ARGS__))
#include "bootsyncd.c"
#include "network.c"
#undef open
#undef fopen
#undef stat
#undef waitpid
#undef main

static void count_stat(const char *path)
{
	if (!strcmp(path, SEQ) || !strcmp(path, RUN ".boot-request"))
		counter_stats++;
}

static void count_open(const char *path)
{
	if (!strcmp(path, UDC)) udc_opens++;
	if (!strcmp(path, TXPW_OPERSTATE_PATH)) link_opens++;
	if (!strcmp(path, SEQ) || !strcmp(path, RUN ".boot-request"))
		counter_opens++;
}

static void put(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");
	assert(f && fputs(s, f) >= 0 && !fclose(f));
}

static void property(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");
	assert(f && fwrite(s, strlen(s) + 1, 1, f) == 1 && !fclose(f));
}

int main(void)
{
	/* Neither a model name alone nor a truncated DT property suffices. */
	property(DT "/model", "M5Stack Tab5");
	property(DT "/soc/usb@50000000/dr_mode", "host");
	put(DT "/soc/usb@50040000/status", "disabled");
	assert(!dt_is(DT "/soc/usb@50040000/status", "disabled"));
	property(DT "/soc/usb@50040000/status", "disabled");
	struct drive d = {.seen = "2:1"};
	struct stat st;
	put(IMAGE, "test");
	assert(!stat(IMAGE, &st));
	d.observed = st.st_mtime;
	put(SEQ, "2\n");
	put(RUN ".boot-request", "1\n");
	put(C6_OBS_PATH, "status=ok\n");
	put(TXPW_OPERSTATE_PATH, "up\n");
	put(TXPW_IFINDEX_PATH, "5\n");
	put(TXPW_RUN_PATH, "11\n");
	put(TXPW_DONE_PATH, "5 11\n");
	uint64_t clock_ms = 0;
	assert(network_step(clock_ms, NET_POLL) == 1000);
	link_opens = 0;
	for (int i = 0; i < 300; ++i) {
		reap_network();
		network_step(clock_ms += 1000, NET_POLL);
		drive_step(&d, clock_ms, 0);
	}
	printf("300 idle ticks: waitpid=%u counter_stat=%u operstate_open=%u counter_open=%u\n",
	       waits, counter_stats, link_opens, counter_opens);
	assert(udc_opens == 1);
	assert(!waits && !counter_stats && link_opens == 300 && counter_opens == 600 && !d.pending);

	/* An inactive radio with no applied power marker only needs the
	 * scheduled C6 samples. A live link must still drop on the next tick. */
	assert(!unlink(TXPW_DONE_PATH) && !unlink(TXPW_OPERSTATE_PATH));
	network_step(clock_ms += 1000, NET_POLL);
	assert(!link_up);
	link_opens = 0;
	for (int i = 0; i < 300; ++i) network_step(clock_ms += 1000, NET_POLL);
	printf("300 inactive ticks: operstate_open=%u\n", link_opens);
	assert(link_opens == 30);

	counter_opens = link_opens = 0;
	for (int i=0; i<30; ++i) {
		clock_ms = sample_at;
		assert(network_step(clock_ms, 0) == clock_ms + 10000);
		assert(drive_step(&d, clock_ms, 0) == clock_ms + 10000);
	}
	assert(udc_opens == 1 && counter_opens == 60 && link_opens == 30 && !waits);
	puts("PASS: five minutes with event sources, 30 scheduled checks");
	return 0;
}
