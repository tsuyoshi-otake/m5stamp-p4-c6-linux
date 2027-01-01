// SPDX-License-Identifier: GPL-2.0-only
#include "net.h"
#define OBS ROOT "/proc/esp32_sdio_h2c_obs"
#define WORKER ROOT "/usr/lib/board/c6-recover"

int stock_owner;

int reserved(void)
{
	return !access(STOCK,F_OK) || !access(RUN ".c6-stock.lock",F_OK);
}

int still_owner(void) { return net_owns() && (!reserved() || stock_owner); }
void recovery_log(const char *msg) { note("%s",msg); }

int c6_link_ok(void)
{
	char line[128];
	if (access(OBS,F_OK)) return 2;
	return read_line(OBS,line,sizeof(line)) || strcmp(line,"status=ok");
}

static void reason(const char *s, void *arg)
{
	const char *key = "print_reset_reason: ";
	const char *p = strstr(s, key);
	if (p) snprintf(arg, 128, "%.127s", p+strlen(key));
}

void report_reset(void)
{
	char why[128] = "unknown";
	stream_command((const char *const[]){ROOT "/bin/dmesg", NULL}, reason, why);
	note("M3-lab: C6 answers again without a reset pulse; its last reset cause: %s", why);
}

static int reinit(int single)
{
	int dead = c6_link_ok() == 1;
	stop_wpa();
	set_iface("wlan0", NULL, NULL, 0);
	if (!still_owner()) return -1;
	if (single && !access(WORKER,X_OK)) {
		/* No parent image during the long reset window. A failed exec
		 * leaves the current image alive, so reuse the in-process path. */
		char *const args[] = {WORKER, dead ? "dead" : "alive", NULL};
		execve(WORKER, args, environ);
	}
	int result = c6_rebind(dead);
	if (!still_owner()) return -1;
	if (result == 2) report_reset();
	return result == 1 ? 1 : 0;
}

int c6_reinit(void) { return reinit(0); }

int recover_link(int single)
{
	switch (c6_link_ok()) {
	case 0: note("M3-lab: C6 link answers again; no re-init"); return 0;
	case 2: note("M3-lab: no C6 driver loaded; no re-init"); return 0;
	}
	note("M3-lab: C6 link is dead; re-initialising the C6");
	stop_udhcpd();
	process("udhcpc", SIGTERM);
	int rc = reinit(single);
	if (rc < 0) return -1;
	if (rc) note("M3-lab: C6 re-init failed; the link watch asks again later");
	return !rc;
}
