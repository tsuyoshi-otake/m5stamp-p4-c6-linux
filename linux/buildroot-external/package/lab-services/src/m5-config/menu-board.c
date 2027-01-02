// SPDX-License-Identifier: GPL-2.0-only
#include "menu.h"
#include <linux/rtc.h>
#include <sys/ioctl.h>
#include <time.h>

static int set_rtc(void)
{
	time_t stamp = time(NULL);
	struct tm now;
	if (stamp == (time_t)-1 || !gmtime_r(&stamp, &now)) return 0;
	struct rtc_time rtc = {
		.tm_year = now.tm_year, .tm_mon = now.tm_mon, .tm_mday = now.tm_mday,
		.tm_hour = now.tm_hour, .tm_min = now.tm_min, .tm_sec = now.tm_sec,
		.tm_wday = now.tm_wday, .tm_yday = now.tm_yday, .tm_isdst = 0
	};
	int fd = open("/dev/rtc0", O_RDWR | O_CLOEXEC);
	if (fd < 0) return 0;
	int ok = ioctl(fd, RTC_SET_TIME, &rtc) == 0;
	close(fd);
	return ok;
}

void menu_datetime(void)
{
	ui_clear();
	ui_say("== Date and time ==");
	char date[16] = "", clock[16] = "", entry[48] = "";
	FILE *f = fopen("/proc/driver/rtc", "r");
	if (f) {
		char row[96];
		while (fgets(row, sizeof(row), f)) {
			char *s = strchr(row, ':');
			if (!s) continue;
			s++;
			s += strspn(s, " \t");
			s[strcspn(s, " \t\r\n")] = 0;
			if (!strncmp(row, "rtc_date", 8)) snprintf(date, sizeof(date), "%.15s", s);
			if (!strncmp(row, "rtc_time", 8)) snprintf(clock, sizeof(clock), "%.15s", s);
		}
		fclose(f);
	}
	if (*date) ui_say(" now: %s %s (rtc)", date, clock);
	else ui_say(" now: (clock unreadable; set it below)");
	struct stat st;
	int rtc = !stat("/dev/rtc0", &st) && S_ISCHR(st.st_mode);
	ui_say(" rtc: %s", rtc ? "present (/dev/rtc0)" : "none");
	if (ui_ask(ui_touch() ? "set time (YYYY-MM-DD HH:MM)" :
		   "  set time YYYY-MM-DD HH:MM (empty cancels): ", entry,
		   ui_touch() ? 17 : sizeof(entry), 0)) return;
	if (*entry) {
		const char *shape = "xxxx-xx-xx xx:xx";
		int valid = strlen(entry) == 16;
		for (int i = 0; valid && i < 16; ++i)
			valid = shape[i] == 'x' ? entry[i] >= '0' && entry[i] <= '9' : entry[i] == shape[i];
		if (!valid) ui_msg("  use YYYY-MM-DD HH:MM");
		else {
			memcpy(entry+16, ":00", 4);
			if (menu_exec(ARGS("/bin/date", "-s", entry), INHERIT, QUIET, 0))
				ui_msg("  rejected by date -s");
			else {
				ui_msg("  clock set");
				if (rtc && set_rtc()) ui_msg("  rtc written");
			}
		}
	}
	ui_pause();
}

static void lp_core(void)
{
	for (;;) {
		ui_clear();
		cfg_refresh();
		ui_say("== LP core ==");
		ui_say(" core:%s  period:%s", cfg_get("lp_core", "(default always)"), cfg_get("lp_period", "(1s)"));
		ui_say(" prog:%s", cfg_get("lp_program", "(lp.bin)"));
		ui_item("1", "lp_core (always|sleep|off)");
		ui_item("2", "lp_program (file name)");
		ui_item("3", "lp_period (e.g. 1s)");
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1: menu_choose("lp_core", "always sleep off", "lp_core"); break;
		case 2: menu_edit("lp_program"); break;
		case 3: menu_choose("lp_period", "500ms 1s 5s 30s 1m 5m 1h", "lp_period"); break;
		}
	}
}

static int has_poweroff(void)
{
	const char *roots[] = {"/sys/bus/platform/devices", "/sys/bus/platform/drivers"};
	for (int n = 0; n < 2; ++n) {
		DIR *d = opendir(roots[n]);
		if (!d) continue;
		struct dirent *de;
		int found = 0;
		while (!found && (de = readdir(d))) {
			char path[M_PATH];
			if (!strstr(de->d_name, "pwroff") || !menu_path(path, roots[n], de->d_name, "")) continue;
			if (n == 0) { found = !access(path, F_OK); break; }
			DIR *sub = opendir(path);
			if (!sub) continue;
			while ((de = readdir(sub))) {
				if (de->d_name[0] == '.' || !strcmp(de->d_name, "module")) continue;
				struct stat st;
				if (!fstatat(dirfd(sub), de->d_name, &st, 0) && S_ISDIR(st.st_mode)) {
					found = 1;
					break;
				}
			}
			closedir(sub);
		}
		closedir(d);
		if (found) return 1;
	}
	return 0;
}

static void sleep_timer(void)
{
	char duration[32] = "";
	if (ui_touch()) {
		char confirm[64];
		if (ui_choose("wake after", "30s 1m 15m 30m 1h 2h", duration, sizeof(duration)) || !*duration) return;
		snprintf(confirm, sizeof(confirm), "deep sleep %s?", duration);
		if (!ui_confirm(confirm)) return;
		ui_clear();
	} else if (ui_ask("  wake after (10, 30s, 15m, 2h; empty cancels): ",
			  duration, sizeof(duration), 0) || !*duration) return;
	if (menu_exec(ARGS("/usr/sbin/deepsleep", duration), INHERIT, INHERIT, 0))
		ui_msg("  sleep request failed");
	ui_pause();
}

void menu_power(void)
{
	for (;;) {
		char path[M_PATH];
		int sleep = menu_path(path, SYS, "deep_sleep", "") && !access(path, W_OK);
		int off = has_poweroff();
		ui_clear();
		cfg_refresh();
		ui_say("== Power ==");
		ui_item("1", "reboot");
		if (sleep) ui_item("2", "deep sleep (wake timer)");
		if (cfg_present("lp_core")) ui_item("3", "LP core settings");
		if (off) ui_item("4", "power off");
		if (cfg_present("charger")) {
			const char *value = cfg_get("charger", "");
			ui_item("5", "battery charger: %s", *value ? value : "auto");
		}
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1:
			if (!ui_confirm("reboot now?")) break;
			ui_say(" rebooting");
			sync();
			if (menu_exec(ARGS("/sbin/reboot"), INHERIT, INHERIT, 0)) ui_msg("  reboot failed");
			break;
		case 2: if (sleep) sleep_timer(); break;
		case 3: if (cfg_present("lp_core")) lp_core(); break;
		case 4:
			if (!off || !ui_confirm("power off now?")) break;
			ui_say(" powering off");
			sync();
			if (menu_exec(ARGS("/sbin/poweroff"), INHERIT, INHERIT, 0)) ui_msg("  power off failed");
			break;
		case 5: if (cfg_present("charger")) menu_choose("charger", "auto on off", "battery charger"); break;
		}
	}
}

static void status_lines(FILE *out)
{
	char path[M_PATH], line[256];
	fputs("== Status ==\n", out);
	FILE *f = fopen(STATUS, "r");
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			fprintf(out, " %s\n", line);
		}
		fclose(f);
	}
	if (!menu_path(path, SYS, "bootfat", "") || !menu_read(path, line, sizeof(line)) || !*line)
		strcpy(line, "n/a");
	fprintf(out, " bootfat: %s\n", line);
	if (menu_reason(line, sizeof(line))) fprintf(out, " save:    NOT SAVED (%s)\n", line);
	else fputs(" save:    normal (changes are saved)\n", out);
	int fd = menu_temp(path);
	*line = 0;
	if (fd >= 0) {
		if (!menu_exec(ARGS(cfg_env("M5CFG_USB_LUN", "/usr/sbin/usb-lun"), "state"), INHERIT, fd, 0))
			menu_read(path, line, sizeof(line));
		close(fd);
		unlink(path);
	}
	fprintf(out, " usb:     %s\n", *line ? line : "no-drive");
	const char *power = cfg_env("M5CFG_PSUPPLY", "/sys/class/power_supply");
	DIR *d = opendir(power);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d))) {
		char capacity[16], state[32] = "";
		if (de->d_name[0] == '.' || !menu_path(path, power, de->d_name, "/capacity") ||
		    !menu_read(path, capacity, sizeof(capacity))) continue;
		if (menu_path(path, power, de->d_name, "/present") &&
		    menu_read(path, line, sizeof(line)) && !strcmp(line, "0"))
			fputs(" battery: none\n", out);
		else {
			if (menu_path(path, power, de->d_name, "/status")) menu_read(path, state, sizeof(state));
			fprintf(out, " battery: %s%% %s\n", capacity, state);
		}
	}
	closedir(d);
}

void menu_status(void)
{
	if (ui_touch()) {
		char path[M_PATH];
		int fd = menu_temp(path);
		if (fd < 0) { ui_msg("  status unavailable"); ui_pause(); return; }
		FILE *f = fdopen(fd, "w");
		if (f) {
			status_lines(f);
			fputs("== sysinfo ==\n", f);
			fflush(f);
			if (menu_exec(ARGS(SYSINFO), INHERIT, fd, 0)) fputs(" sysinfo unavailable\n", f);
			fclose(f);
			ui_page(path);
		} else close(fd);
		unlink(path);
		return;
	}
	for (;;) {
		ui_clear();
		status_lines(stdout);
		ui_say("%s", "");
		ui_item("1", "sysinfo");
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1:
			ui_clear();
			menu_exec(ARGS(SYSINFO), INHERIT, INHERIT, 0);
			ui_pause();
			break;
		}
	}
}
