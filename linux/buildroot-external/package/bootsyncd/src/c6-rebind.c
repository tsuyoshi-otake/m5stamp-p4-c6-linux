// SPDX-License-Identifier: GPL-2.0-only
/* Standalone S40network C6 recovery after the controller has quiesced Wi-Fi.
 * Both boards dedicate this MMC host to the C6. Rebinding the SDIO
 * function alone would leave the card address and bus state stale. */
#include "watch-io.h"

#ifndef ROOT
#define ROOT ""
#endif
#define HOST "50083000.mmc"
#define DRIVER ROOT "/sys/bus/platform/drivers/dw_mmc/"
#define DEVICE ROOT "/sys/bus/platform/devices/" HOST
#define MODEL ROOT "/sys/firmware/devicetree/base/model"
#define WLAN ROOT "/sys/class/net/wlan0/ifindex"

extern void recovery_log(const char *message);
extern void wait_seconds(unsigned int seconds);
extern int poke(const char *address, const char *mask);
extern int still_owner(void);

static void unbind_host(void)
{
	if (!access(DRIVER HOST, F_OK))
		(void)write_text(DRIVER "unbind", HOST "\n");
}

static int bind_wait(unsigned int seconds)
{
	if (!still_owner()) return 1;
	/* A racing bind can fail when the host is already bound. As in
	 * S40network, only a registered wlan0 confirms recovery. */
	(void)write_text(DRIVER "bind", HOST "\n");
	while (seconds--) {
		if (!access(WLAN, F_OK)) return 0;
		wait_seconds(1);
	}
	return 1;
}

int reset_pulse(void)
{
	char model[96];
	const char *enable, *low, *high, *mask;
	int fd = open(MODEL, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 1;
	ssize_t n = read(fd, model, sizeof(model));
	close(fd);
	if (n <= 0 || (size_t)n == sizeof(model)) return 1;
	model[n] = 0;
	if (strstr(model, "Tab5")) {
		/* GPIO15, bank 0. */
		enable = "0x500e0024"; low = "0x500e000c";
		high = "0x500e0008"; mask = "0x8000";
	} else if (strstr(model, "Stamp")) {
		/* GPIO42, bank 1 bit 10. */
		enable = "0x500e0030"; low = "0x500e0018";
		high = "0x500e0014"; mask = "0x400";
	} else {
		return 1;
	}
	/* Never begin a pulse after losing the network/OTA reservation.
	 * Once asserted, always finish the pulse to release the C6. */
	if (!still_owner() || poke(enable, mask) || poke(low, mask)) return 1;
	wait_seconds(1);
	return poke(high, mask);
}

/* 0 = recovered after pulse attempt, 1 = failed, 2 = recovered without
 * a pulse. The controller reports the preserved reset cause in the last case. */
int c6_rebind(int dead)
{
	if (access(DRIVER "bind", F_OK) ||
	    (access(DRIVER HOST, F_OK) && access(DEVICE, F_OK))) {
		recovery_log("M3-lab: C6 re-init skipped: no mmc host to rebind");
		return 1;
	}
	recovery_log(dead ?
		"M3-lab: C6 re-init: rebinding mmc host " HOST " (the C6 link was dead)" :
		"M3-lab: C6 re-init: rebinding mmc host " HOST " (the C6 link was alive)");
	/* Let a five-second in-flight firmware command time out first. */
	wait_seconds(6);
	if (!still_owner()) return 1;
	unbind_host();
	if (dead) {
		wait_seconds(2);
		if (!bind_wait(10)) return 2;
		if (!still_owner()) return 1;
		recovery_log("M3-lab: C6 did not come back by itself; pulsing its reset");
		unbind_host();
	}
	if (reset_pulse())
		recovery_log("M3-lab: C6 reset GPIO unknown on this board; rebinding anyway");
	wait_seconds(3);
	if (!bind_wait(15)) return 0;
	recovery_log("M3-lab: wlan0 did not return after C6 re-init");
	return 1;
}
