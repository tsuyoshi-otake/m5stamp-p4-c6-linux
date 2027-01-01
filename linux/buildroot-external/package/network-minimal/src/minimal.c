// SPDX-License-Identifier: GPL-2.0-only
/* M2/M3 bring-up: verify the selected module synchronously, then leave the
 * console free while the C6 enumerates. No association or lab services. */
#include "net.h"

static int wait_wlan(void)
{
	for (int i = 0; i < 30; i++) {
		if (!access(WLAN "ifindex", F_OK)) {
			set_iface("wlan0", NULL, NULL, 1);
			CMD(ROOT "/sbin/udhcpc", "-i", "wlan0", "-q", "-n",
			    "-t", "5", "-T", "3", "-A", "5");
			if (!has_ip())
				note("wlan0 DHCP returned without an IPv4 address");
			return 0;
		}
		wait_seconds(1);
	}
	note("wlan0 did not appear during first-boot DHCP window");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2) {
		if (!strcmp(argv[1], "start")) {
			int rc = load_sdio();
			if (rc)
				return rc;
			return SPAWN(ROOT "/etc/init.d/S40network", "--wait-wlan") < 0;
		}
		if (!strcmp(argv[1], "--wait-wlan"))
			return wait_wlan();
		if (!strcmp(argv[1], "stop")) {
			process("udhcpc", SIGTERM);
			return 0;
		}
	}
	fprintf(stderr, "Usage: %s {start|stop}\n", argv[0]);
	return 1;
}
