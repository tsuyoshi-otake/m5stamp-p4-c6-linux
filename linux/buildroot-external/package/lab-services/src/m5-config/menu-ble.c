// SPDX-License-Identifier: GPL-2.0-only
/* BLE pairing helpers handle the actual protocol. The menu owns persistence
 * so the staging tool can exit before the FAT writer takes memory. */
#include "menu.h"

#define BONDS cfg_env("M5CFG_BLE_BONDS", "/tmp/ble-bonds.dat")
#define INIT cfg_env("M5CFG_BLE_INITD", "/etc/init.d/S95blekbd")
#define HOLD cfg_env("M5CFG_BLE_STATUS", "/run/ble-kbd.status")
#define MAX_DEVICES 48

struct devices {
	char addr[MAX_DEVICES][18];
	char name[MAX_DEVICES][24];
	char options[MAX_DEVICES * 34];
	int count;
};

static int address(const char *s)
{
	if (strlen(s) != 17) return 0;
	for (int i = 0; i < 17; ++i)
		if (i % 3 == 2 ? s[i] != ':' : !strchr("0123456789abcdefABCDEF", s[i])) return 0;
	return 1;
}

static int known(const struct devices *d, const char *addr)
{
	for (int i = 0; i < d->count; ++i)
		if (!strcmp(d->addr[i], addr)) return 1;
	return 0;
}

static void add(struct devices *d, char *line)
{
	char *p = strpbrk(line, " \t\r\n");
	if (p) *p++ = 0;
	if (!address(line) || d->count == MAX_DEVICES || known(d, line)) return;
	char *name = p ? strstr(p, "name=") : NULL;
	name = name && name[5] ? name+5 : line;
	int i = d->count++;
	strcpy(d->addr[i], line);
	/* A device name can contain terminal control bytes, whitespace, or
	 * punctuation. Keep it one printable token. Resolve by slot only. */
	size_t n = 0;
	for (; n < sizeof(d->name[i])-1 && name[n] && name[n] != '\n' && name[n] != '\r'; ++n) {
		unsigned char c = name[n];
		d->name[i][n] = c <= ' ' || c == 127 ? '_' : c;
	}
	d->name[i][n] = 0;
	if (!n) strcpy(d->name[i], line);
	size_t used = strlen(d->options);
	snprintf(d->options+used, sizeof(d->options)-used, "%s_(%s) ", d->name[i], line+12);
}

static int hints(const struct devices *d)
{
	FILE *f = fopen(HOLD, "r");
	if (!f) return 0;
	int refused = 0;
	char line[160];
	while (fgets(line, sizeof(line), f)) {
		char *state = strchr(line, ' ');
		if (!state) continue;
		*state++ = 0;
		if (!address(line) || (d && !known(d, line))) continue;
		state[strcspn(state, " \t\r\n")] = 0;
		if (!strcmp(state, "refused")) {
			refused = 1;
			if (d) printf("%s: this keyboard no longer accepts the Tab5 -- put it in pairing mode, then \"scan & pair\"\n", line);
		} else if (d && !strcmp(state, "failing"))
			printf("%s: not usable as a keyboard right now (the Tab5 keeps retrying)\n", line);
	}
	fclose(f);
	return refused;
}

static int active(void)
{
	const char *proc = cfg_env("M5CFG_PROC", "/proc");
	DIR *dir = opendir(proc);
	if (!dir) return 0;
	int found = 0;
	struct dirent *de;
	while ((de = readdir(dir))) {
		char path[M_PATH], comm[24];
		if (*de->d_name < '0' || *de->d_name > '9') continue;
		if (menu_path(path, proc, de->d_name, "/comm") &&
		    menu_read(path, comm, sizeof(comm)) && !strcmp(comm, "ble-kbd")) {
			found = 1;
			break;
		}
	}
	closedir(dir);
	return found;
}

static int restart(void)
{
	for (int n = 0; n < 3 && !ui_stopped(); ++n) {
		menu_exec(ARGS(INIT, "restart"), INHERIT, QUIET, 0);
		if (active()) return 1;
		usleep(200000);
		if (active()) return 1;
	}
	if (menu_exec(ARGS(BLE, "daemon"), QUIET, QUIET, 1)) return 0;
	usleep(200000);
	(void)waitpid(-1, NULL, WNOHANG);
	return active();
}

static int persist(void)
{
	for (int n = 0; n < 4 && !ui_stopped(); n++) {
		int rc = menu_exec(ARGS(WRITER, ui_touch() ? "touch-put" : "menu-put",
					BONDS, "ble-bonds.dat"), INHERIT, INHERIT, 0);
		if (!rc) return 1;
		if (rc == 2 || rc == 3 || n == 3) return 0;
		ui_msg("  busy (low memory), tap again");
		usleep(200000);
	}
	return 0;
}

static void update(int pair, const char *addr)
{
	/* Pairing passkeys must go straight to the terminal, never a capture file. */
	int rc = menu_exec(ARGS(BLE, pair ? "pair" : "forget", addr), INHERIT, INHERIT, 0);
	if (pair) {
		if (rc != 0 && rc != 7 && rc != 8) return;
		if (!rc || (rc == 8 && persist())) ui_msg("  bond saved to the boot image");
		else ui_msg("  bond works this boot only (not saved)");
		if (restart()) ui_msg("  press a key on the keyboard to connect");
		else ui_msg("  keyboard service did not start (low memory)");
	} else if (rc == 0 || rc == 8) {
		if (rc == 8 && !persist()) ui_msg("  not saved -- the removal is this boot only");
		struct stat st;
		/* A failed size check must never be mistaken for an empty store. */
		int exists = !stat(BONDS, &st);
		if (exists ? S_ISREG(st.st_mode) && st.st_size <= 8 : errno == ENOENT)
			menu_exec(ARGS(INIT, "stop"), INHERIT, QUIET, 0);
	}
}

static int collect(struct devices *d, int scan, int show)
{
	char path[M_PATH], line[384];
	int fd = menu_temp(path);
	if (fd < 0) return -1;
	unlink(path);
	int rc = menu_exec(ARGS(BLE, scan ? "scan" : "list", scan ? "8" : NULL), INHERIT, fd, 0);
	if (rc || lseek(fd, 0, SEEK_SET) < 0) { close(fd); return -1; }
	FILE *f = fdopen(fd, "r");
	if (!f) { close(fd); return -1; }
	while (fgets(line, sizeof(line), f)) {
		if (show) fputs(line, stdout);
		add(d, line);
	}
	fclose(f);
	return 0;
}

static void options(int item)
{
	struct devices devices;
	devices.count = 0;
	*devices.options = 0;
	int pair = item == 1;
	if (pair && ui_touch()) ui_msg(" scanning 8 s ...");
	if (item == 2 && ui_touch()) ui_clear();
	if (collect(&devices, pair, !ui_touch() || item == 2)) {
		ui_msg(pair ? "  scan failed; check Bluetooth and retry" : "  list failed");
		ui_pause();
		return;
	}
	if (item == 2) hints(&devices);
	else if (!ui_touch()) {
		char addr[48] = "";
		if (ui_ask(pair ? "  address AA:BB:.. (empty cancels): " : "  address or all (empty cancels): ",
			   addr, sizeof(addr), 0)) return;
		if (address(addr) || (!pair && !strcmp(addr, "all"))) update(pair, addr);
		else if (*addr) ui_msg("  invalid address");
	} else if (!devices.count) ui_msg(pair ? "  no keyboards found" : "  none bonded");
	else {
		char selected[64];
		if (ui_choose(pair ? "pair which?" : "forget which?", devices.options,
			      selected, sizeof(selected))) return;
		int i = ui_choice_index();
		if (i < 0 || i >= devices.count) return;
		if (!pair) {
			char prompt[64];
			snprintf(prompt, sizeof(prompt), "forget %s?", devices.name[i]);
			if (!ui_confirm(prompt)) return;
		}
		ui_clear();
		if (pair) ui_say("== pairing %s (%s) ==", devices.name[i], devices.addr[i]);
		update(pair, devices.addr[i]);
	}
	ui_pause();
}

void menu_ble(void)
{
	if (setenv("BLE_KBD_PERSIST", "0", 1)) return;
	for (;;) {
		ui_clear();
		ui_say("== Bluetooth keyboard ==");
		if (hints(NULL)) ui_say("  ! a bonded keyboard no longer accepts the Tab5 -- pair it again");
		ui_item("1", "scan & pair");
		ui_item("2", "paired keyboards");
		ui_item("3", "forget a keyboard");
		ui_item("0", "back");
		int item = menu_pick();
		if (!item) return;
		if (item >= 1 && item <= 3) options(item);
	}
}
