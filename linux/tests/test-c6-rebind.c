// SPDX-License-Identifier: GPL-2.0-only
/* Run in a scratch directory. Model the MMC driver, GPIO and elapsed time
 * while using the production polling and recovery decisions. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>
#include "watch-io.h"

#define ROOT "fixture"
static int driver_write(const char *path, const char *value);
#define write_text driver_write
#include "c6-rebind.c"
#undef write_text

static const char stamp[] = "Stamp-P4 Rev0.15 (M1)", tab5[] = "M5Stack Tab5";
static unsigned now, ready_at, lose_at, ota_at, binds, unbinds, pulses, fail_at;
static unsigned bound_at[2], unbound_at[2], poked_at[3];
static const char *addresses[3], *masks[3], *last_log;

static void put(const char *path, const char *value)
{
	assert(!write_text(path, value));
}

static void remove_node(const char *path)
{
	assert(!unlink(path) || errno == ENOENT);
}

static void setup(const char *model)
{
	now = ready_at = lose_at = ota_at = 0;
	binds = unbinds = pulses = fail_at = 0;
	last_log = "";
	remove_node(WLAN);
	remove_node(MODEL);
	if (model) {
		/* A device-tree string includes a terminating NUL. */
		FILE *f = fopen(MODEL, "wb");
		assert(f && fwrite(model, strlen(model) + 1, 1, f) == 1 && !fclose(f));
	}
	put(DRIVER "bind", "");
	put(DRIVER HOST, "");
	put(DEVICE, "");
}

int still_owner(void)
{
	return (!lose_at || now < lose_at) && (!ota_at || now < ota_at);
}

void recovery_log(const char *s)
{
	last_log = s;
}

void wait_seconds(unsigned int seconds)
{
	now += seconds;
	if (ready_at && now == ready_at) put(WLAN, "5\n");
}

static int driver_write(const char *path, const char *value)
{
	assert(still_owner() && !strcmp(value, "50083000.mmc\n"));
	if (!strcmp(path, DRIVER "unbind")) {
		assert(unbinds < 2 && !access(DRIVER HOST, F_OK));
		unbound_at[unbinds++] = now;
		remove_node(DRIVER HOST);
		remove_node(WLAN);
	} else {
		assert(!strcmp(path, DRIVER "bind") && binds < 2);
		bound_at[binds++] = now;
		put(DRIVER HOST, "");
		if (ready_at == now) put(WLAN, "5\n");
	}
	return 0;
}

int poke(const char *address, const char *mask)
{
	/* Finish releasing an already asserted reset even after lock loss. */
	assert(pulses < 3 && (still_owner() || pulses == 2));
	addresses[pulses] = address;
	masks[pulses] = mask;
	poked_at[pulses++] = now;
	return pulses == fail_at;
}

static void check_pulse(unsigned t, const char *enable, const char *low,
			const char *high, const char *mask)
{
	assert(pulses == 3 && poked_at[0] == t && poked_at[1] == t && poked_at[2] == t + 1);
	assert(!strcmp(addresses[0], enable) && !strcmp(addresses[1], low));
	assert(!strcmp(addresses[2], high));
	for (int i = 0; i < 3; ++i) assert(!strcmp(masks[i], mask));
}

int main(void)
{
	const char *dirs[] = {
		ROOT, ROOT "/sys", ROOT "/sys/bus", ROOT "/sys/bus/platform",
		ROOT "/sys/bus/platform/drivers", DRIVER, ROOT "/sys/bus/platform/devices",
		ROOT "/sys/class", ROOT "/sys/class/net", ROOT "/sys/class/net/wlan0",
		ROOT "/sys/firmware", ROOT "/sys/firmware/devicetree",
		ROOT "/sys/firmware/devicetree/base"
	};
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i)
		assert(!mkdir(dirs[i], 0700));

	setup(stamp);
	ready_at = 17; /* Last poll of the ten-second no-pulse window. */
	assert(c6_rebind(1) == 2 && now == 17 && !pulses);
	assert(unbinds == 1 && unbound_at[0] == 6 && binds == 1 && bound_at[0] == 8);

	setup(tab5);
	ready_at = 36; /* Last poll of the fifteen-second fallback window. */
	assert(!c6_rebind(1) && now == 36);
	assert(unbinds == 2 && unbound_at[0] == 6 && unbound_at[1] == 18);
	assert(binds == 2 && bound_at[0] == 8 && bound_at[1] == 22);
	check_pulse(18, "0x500e0024", "0x500e000c", "0x500e0008", "0x8000");

	setup(stamp);
	remove_node(DRIVER HOST); /* Interrupted earlier recovery. */
	ready_at = 10;
	assert(!c6_rebind(0) && !unbinds && binds == 1 && bound_at[0] == 10);
	check_pulse(6, "0x500e0030", "0x500e0018", "0x500e0014", "0x400");

	setup(tab5);
	ready_at = 37; /* Too late for the last poll. */
	assert(c6_rebind(1) == 1 && now == 37 && binds == 2);
	assert(strstr(last_log, "wlan0 did not return"));

	setup(stamp);
	remove_node(DRIVER HOST);
	remove_node(DEVICE);
	assert(c6_rebind(1) == 1 && !now && !binds && !pulses);
	assert(strstr(last_log, "no mmc host"));
	setup(stamp);
	remove_node(DRIVER "bind");
	assert(c6_rebind(0) == 1 && !now && !unbinds);

	setup(NULL);
	assert(c6_rebind(0) == 1 && !pulses && binds == 1 && now == 24);
	setup("unknown board");
	ready_at = 9;
	assert(!c6_rebind(0) && !pulses && binds == 1);
	setup(tab5);
	fail_at = 1;
	assert(c6_rebind(0) == 1 && pulses == 1 && binds == 1);

	setup(tab5);
	lose_at = 6;
	assert(c6_rebind(1) == 1 && !unbinds && !binds && !pulses);
	setup(stamp);
	ota_at = 18;
	assert(c6_rebind(1) == 1 && unbinds == 1 && binds == 1 && !pulses);
	setup(tab5);
	lose_at = 7;
	assert(c6_rebind(0) == 1 && unbinds == 1 && !binds);
	check_pulse(6, "0x500e0024", "0x500e000c", "0x500e0008", "0x8000");
	puts("PASS: C6 MMC recovery timings, GPIO and ownership");
	return 0;
}
