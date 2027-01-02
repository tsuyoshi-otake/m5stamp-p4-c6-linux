// SPDX-License-Identifier: GPL-2.0-only
#include "menu.h"

/* Preview writes use the device units. Undo the exact original value,
 * including rounding differences when converting to a percentage. */
static char light[M_PATH];
static int initial, maximum;

static void preview(int pct, int restore)
{
	if (maximum < 1 || maximum > 20000000) return;
	FILE *out = fopen(light, "w");
	if (out) {
		fprintf(out, "%d\n", restore ? initial : pct * maximum / 100);
		fclose(out);
	}
}

static void brightness(void)
{
	char raw[32], value[32] = "", max_path[M_PATH];
	const char *root = cfg_env("M5CFG_BLDIR", "/sys/class/backlight");
	DIR *d = opendir(root);
	if (!d) return;
	struct dirent *de;
	initial = -1;
	maximum = 0;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' || !menu_path(light, root, de->d_name, "/brightness") ||
		    !menu_read(light, raw, sizeof(raw))) continue;
		initial = atoi(raw);
		if (menu_path(max_path, root, de->d_name, "/max_brightness") &&
		    menu_read(max_path, raw, sizeof(raw))) maximum = atoi(raw);
		break;
	}
	closedir(d);
	ui_clear();
	ui_say("== Display ==");
	if (maximum <= 0 || maximum > 20000000 || initial < 0 || initial > maximum) {
		ui_say(" no backlight device");
		ui_pause();
		return;
	}
	int pct = initial * 100 / maximum;
	ui_say(" brightness: %d%%", pct);
	menu_nosave();
	if (ui_touch()) {
		ui_preview(preview);
		if (ui_adjust("brightness", pct, 5, 100, 5, value, sizeof(value))) return;
	} else if (ui_ask("  new brightness 5-100 (empty cancels): ", value, sizeof(value), 0)) return;
	if (!*value) ui_msg("  unchanged");
	else {
		if (*value != '0' && strlen(value) <= 3 &&
		    strspn(value, "0123456789") == strlen(value) && atoi(value) >= 5 && atoi(value) <= 100) {
			preview(atoi(value), 0);
			ui_msg("  set to %s%%", value);
		}
		menu_save("brightness", value);
	}
	ui_pause();
}

static void color(void)
{
	static char current[24];
	const char *options = "white green amber orange cyan blue pink red lcd";
	if (!ui_touch()) { menu_choose("text_color", options, "text colour"); return; }
	if (!*current) {
		cfg_refresh();
		snprintf(current, sizeof(current), "%.23s", cfg_get("text_color", "white"));
	}
	char title[64], selected[24] = "";
	snprintf(title, sizeof(title), "text colour (now: %s)", *current ? current : "white");
	if (ui_choose(title, options, selected, sizeof(selected))) return;
	if (!*selected) ui_msg("  unchanged");
	else {
		strcpy(current, selected);
		ui_palette(current);
		ui_clear();
		ui_say("== text colour (now: %s) ==", current);
		menu_save("text_color", current);
	}
	ui_pause();
}

void menu_display(void)
{
	int has_bl = cfg_present("brightness"), has_tc = cfg_present("text_color");
	if (!has_bl) { if (has_tc) color(); return; }
	if (!has_tc) { brightness(); return; }
	for (;;) {
		ui_clear();
		ui_say("== Display ==");
		ui_item("1", "brightness");
		ui_item("2", "text colour");
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1: brightness(); break;
		case 2: color(); break;
		}
	}
}

void menu_ports(void)
{
	for (;;) {
		ui_clear();
		cfg_refresh();
		ui_say("== Ports (expander) ==");
		ui_say(" ext5v_en:%s  ext_ant_en:%s", cfg_get("ext5v_en", "0"), cfg_get("ext_ant_en", "0"));
		ui_item("1", "ext5v_en 0/1 (EXT header 5 V)");
		ui_item("2", "ext_ant_en 0/1 (MMCX antenna)");
		if (cfg_present("camera")) ui_item("3", "camera on/off (reboot to apply)");
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1: menu_edit("ext5v_en"); break;
		case 2: menu_edit("ext_ant_en"); break;
		case 3: if (cfg_present("camera")) menu_choose("camera", "on off", "camera"); break;
		}
	}
}

int menu_has_sound(void)
{
	if (access("/usr/bin/pcm-sine", X_OK)) return 0;
	DIR *d = opendir("/dev/snd");
	if (!d) return 0;
	struct dirent *de;
	int found = 0;
	while ((de = readdir(d))) {
		if (!strncmp(de->d_name, "pcm", 3)) { found = 1; break; }
	}
	closedir(d);
	return found;
}

void menu_sound(void)
{
	for (;;) {
		ui_clear();
		ui_say("== Sound ==");
		ui_item("1", "test tone (2 s)");
		ui_item("2", "record 3 s and play back");
		ui_item("0", "back");
		int item = menu_pick();
		if (!item) return;
		if (ui_touch()) ui_clear();
		if (item == 1) {
			if (menu_exec(ARGS("/usr/bin/pcm-sine", "0", "2", "440", "-12"), INHERIT, INHERIT, 0))
				ui_msg("  tone failed");
		} else if (item == 2) {
			char name[M_PATH];
			int fd = menu_temp(name);
			if (fd < 0) ui_msg("  record failed");
			else {
				close(fd);
				if (menu_exec(ARGS("/usr/bin/pcm-rec", "0", "3", "0", name), INHERIT, QUIET, 0))
					ui_msg("  record failed");
				else if (menu_exec(ARGS("/usr/bin/pcm-play", "0", name), INHERIT, INHERIT, 0))
					ui_msg("  play failed");
				unlink(name);
			}
		}
		ui_pause();
	}
}
