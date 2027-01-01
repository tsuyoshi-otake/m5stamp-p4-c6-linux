// SPDX-License-Identifier: GPL-2.0-only
/* Shared SDIO admission policy. The minimal bring-up image refuses to
 * attest a preloaded driver. The interactive image supports live reload. */
#include "net.h"
#include <sys/syscall.h>
#include <sys/klog.h>
#define CLOCK_FILE ROOT "/sys/module/esp32_sdio/parameters/clockspeed"

#ifndef NET_MINIMAL
void set_debug(void)
{
	char value[32];
	int verbose = !setting(ROOT "/tmp/config.txt", "debug", value, sizeof(value)) &&
		      !strcmp(value, "1");
	if (verbose) note("M3-lab: debug=1: console loglevel 8 (all kernel messages)");
#ifdef NET_TEST
	put_file(RUN "test-loglevel", verbose ? "8" : "4");
#else
	klogctl(8, NULL, verbose ? 8 : 4);
#endif
}
#endif

static int valid_clock(const char *s)
{
#ifndef NET_MINIMAL
	if (!strcmp(s,"20") || !strcmp(s,"40")) return 1;
#endif
	return !strcmp(s,"1") || !strcmp(s,"2") || !strcmp(s,"5") || !strcmp(s,"10");
}

static int preloaded(void)
{
	FILE *f = fopen(ROOT "/proc/modules", "r");
	if (!f) return 0;
	char line[256];
	int yes = 0;
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, "esp32_sdio ", 11)) { yes = 1; break; }
	}
	fclose(f);
	return yes;
}

/* Load the uncompressed module straight from its fd. Older kernels may
 * still require the userspace insmod path. */
static int insert(const char *ko, const char *option)
{
#if defined(SYS_finit_module) && !defined(NET_TEST)
	int fd = open(ko, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		long rc = syscall(SYS_finit_module, fd, option, 0);
		int saved = errno;
		close(fd);
		if (!rc) return 0;
		if (saved != ENOSYS) return 1;
	}
#endif
	return CMD(ROOT "/sbin/insmod", ko, option);
}

int load_sdio(void)
{
	char speed[48] = "", krel[96], ko[512], option[64], param[64];
	const char *want = getenv("ES_SDIO_MHZ");
	if (!want || !*want) {
#ifndef NET_MINIMAL
		setting(ROOT "/tmp/config.txt", "sdio_mhz", speed, sizeof(speed));
		if (*speed && !valid_clock(speed)) {
			note("M3-lab: ignoring sdio_mhz=%s (use 1, 2, 5, 10, 20 or 40)", speed);
			speed[0] = 0;
		}
#endif
		if (!*speed) read_line(ROOT "/etc/board/sdio-clock-mhz", speed, sizeof(speed));
		want = *speed ? speed : "5";
	}
	if (!valid_clock(want)) {
		fprintf(stderr, "ES_SDIO_CLOCK_FAIL invalid requested_mhz=%s\n", want);
		return 70;
	}
	if (preloaded()) {
#ifdef NET_MINIMAL
		fprintf(stderr,"ES_SDIO_PRELOADED=1 requested_mhz=%s\n",want);
		return 70;
#else
		note("ES_SDIO_PRELOADED=1 requested_mhz=%s (reusing loaded module)", want);
		return 0;
#endif
	}
	if (read_line(ROOT "/proc/sys/kernel/osrelease", krel, sizeof(krel))) return 70;
	snprintf(ko, sizeof(ko), ROOT "/lib/modules/%s/updates/esp32_sdio.ko", krel);
	if (access(ko, F_OK))
		snprintf(ko, sizeof(ko), ROOT "/lib/modules/%s/extra/esp32_sdio.ko", krel);
	if (access(ko, F_OK)) {
		fprintf(stderr,"ES_SDIO_INSMOD_FAIL missing_ko=%s requested_mhz=%s\n", ko, want);
		return 70;
	}
	snprintf(option, sizeof(option), "clockspeed=%s", want);
	int rc = insert(ko, option);
	if (rc) {
		fprintf(stderr,"ES_SDIO_INSMOD_FAIL rc=%d ko=%s requested_mhz=%s\n", rc, ko, want);
		return rc;
	}
	if (read_line(CLOCK_FILE, param, sizeof(param))) {
		fprintf(stderr, "ES_SDIO_CLOCK_FAIL module_param_unavailable source=S40 requested_mhz=%s\n", want);
		return 70;
	}
	if (strcmp(param, want)) {
		fprintf(stderr, "ES_SDIO_CLOCK_FAIL source=S40 requested_mhz=%s module_param_mhz=%s\n", want, param);
		return 70;
	}
	char hash[128];
	if (CAPTURE(hash, sizeof(hash), ROOT "/usr/bin/sha256sum", ko)) hash[0] = 0;
	hash[strcspn(hash, " \r\n")] = 0;
	printf("ES_SDIO_LOAD_OK source=S40 requested_mhz=%s module_param_mhz=%s module_sha256=%s\n",
	       want, param, *hash ? hash : "unavailable");
	fflush(stdout);
	return 0;
}
