// SPDX-License-Identifier: GPL-2.0-only
/* m5-config interactive front end. Keep the editor and its drive state in
 * a separate executable, so opening a menu never reserves a flash update. */
#include "menu.h"

/* Never parse a shell command. With vfork, only touch the child's private
 * descriptor table before execve or _exit. No stdio or allocation there. */
static pid_t start(const char *const args[], int input, int output)
{
	pid_t child = vfork();
	if (child) return child;
	if (input >= 0 && dup2(input, STDIN_FILENO) < 0) _exit(126);
	if (output >= 0 && (dup2(output, STDOUT_FILENO) < 0 ||
			    dup2(output, STDERR_FILENO) < 0)) _exit(126);
	execv(args[0], (char *const *)args);
	_exit(127);
}

int menu_exec(const char *const args[], int input, int output, int background)
{
	if (ui_stopped()) return 130;
	fflush(NULL);
	int nullfd = -1;
	if (output == QUIET || input == QUIET) {
		nullfd = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (nullfd < 0) return 126;
	}
	pid_t child = start(args, input == QUIET ? nullfd : input, output == QUIET ? nullfd : output);
	if (nullfd >= 0) close(nullfd);
	if (child < 0) return 126;
	if (background) return 0;
	int status;
	while (waitpid(child, &status, 0) < 0)
		if (errno != EINTR) return 126;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

int menu_temp(char *name)
{
	strcpy(name, "/tmp/m5cfg-XXXXXX");
	int fd = mkstemp(name);
	if (fd >= 0) {
		if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
			close(fd);
			unlink(name);
			return -1;
		}
	}
	return fd;
}

int menu_path(char *path, const char *root, const char *name, const char *leaf)
{
	int n = snprintf(path, M_PATH, "%s/%s%s", root, name, leaf);
	return n >= 0 && n < M_PATH;
}

int menu_read(const char *path, char *buf, size_t cap)
{
	FILE *f = fopen(path, "r");
	int ok = f && fgets(buf, cap, f);
	if (f) fclose(f);
	if (!ok) *buf = 0;
	buf[strcspn(buf, "\r\n")] = 0;
	return ok;
}

int menu_pick(void)
{
	char num[16] = "";
	if (ui_stopped() || ui_pick(num, sizeof(num))) return 0;
	if (!strcmp(num, "10")) return 10;
	return *num >= '0' && *num <= '9' && !num[1] ? *num - '0' : -1;
}

int menu_reason(char *reason, size_t cap)
{
	char path[M_PATH];
	if (!menu_path(path, RUN, ".boot-nosave", "") || access(path, F_OK)) return 0;
	menu_read(path, reason, cap);
	return 1;
}

void menu_nosave(void)
{
	char reason[140];
	if (!menu_reason(reason, sizeof(reason))) return;
	const char *why = *reason ? reason : "boot image unreadable";
	if (ui_touch()) ui_say("  ! NOT SAVED: %s", why);
	else {
		ui_say("  ! NOT SAVED this boot:");
		ui_say("    %s", why);
	}
}

/* The input, even when it is a literal dash, never appears in argv or a
 * temporary file. Limit the prefilled pipe to a single Linux page. */
int menu_save(const char *key, const char *value)
{
	int fd[2];
	size_t n = strlen(value);
	ui_message_area();
	if (n >= 4096 || strpbrk(value, "\r\n") || pipe2(fd, O_CLOEXEC)) {
		ui_msg("  cannot prepare value");
		return 1;
	}
	int ok = write(fd[1], value, n) == (ssize_t)n && write(fd[1], "\n", 1) == 1;
	close(fd[1]);
	int rc = ok ? menu_exec(ARGS(WRITER, ui_touch() ? "touch-set" : "menu-set", key, "-"),
			       fd[0], INHERIT, 0) : 126;
	close(fd[0]);
	if (rc >= 126) ui_msg("  save failed or interrupted");
	return rc;
}

static void erase_input(char *p, size_t n)
{
	volatile char *v = p;
	while (n--) *v++ = 0;
}

static void edit(const char *key, const char *prompt)
{
	char buf[1024] = "";
	size_t cap = sizeof(buf);
	int secret = cfg_secret(key);
	if (ui_touch()) {
		if (!strcmp(key, "hostname") || !strcmp(key, "wifi_ssid")) cap = 33;
		else if (!strcmp(key, "wifi_psk")) cap = 64;
		else if (secret) cap = 65;
		else if (!strcmp(key, "ext5v_en") || !strcmp(key, "ext_ant_en")) cap = 2;
	}
	while (!ui_stopped() && !ui_ask(ui_touch() ? key : prompt, buf, cap, secret)) {
		if (!*buf) {
			ui_msg("  unchanged");
			ui_pause();
			break;
		}
		int rc = menu_save(key, buf);
		if (!rc && !secret && !ui_touch()) {
			cfg_refresh();
			ui_msg("  -> %s: %s", key, cfg_display(key));
		}
		/* A staged or unconfirmed save may already have modified the
		 * image, so never repeat it automatically. */
		if (rc != 1) { ui_pause(); break; }
		if (ui_touch()) ui_pause();
	}
	erase_input(buf, sizeof(buf));
}

void menu_edit(const char *key)
{
	char prompt[96];
	snprintf(prompt, sizeof(prompt), "  new %s (empty cancels): ", key);
	edit(key, prompt);
}

void menu_choose(const char *key, const char *options, const char *label)
{
	if (!ui_touch()) {
		char prompt[160];
		snprintf(prompt, sizeof(prompt), "  %s (%s, empty cancels): ", key, options);
		edit(key, prompt);
		return;
	}
	char value[64] = "";
	if (ui_choose(label, options, value, sizeof(value))) return;
	if (*value) menu_save(key, value);
	else ui_msg("  unchanged");
	ui_pause();
}

static void wifi(void)
{
	for (;;) {
		ui_clear();
		cfg_refresh();
		char ip[72] = "no ip", line[192];
		FILE *f = fopen(STATUS, "r");
		if (f) {
			while (fgets(line, sizeof(line), f)) {
				if (strncmp(line, "ip_address=", 11)) continue;
				line[strcspn(line, "\r\n")] = 0;
				if (line[11]) snprintf(ip, sizeof(ip), "%.71s", line+11);
			}
			fclose(f);
		}
		const char *mode = cfg_display("wifi_mode");
		const char *ssid = cfg_display("wifi_ssid");
		ui_say("== Wi-Fi ==");
		ui_say(" %s %s %s", mode, !strcmp(ssid, "(unset)") ? "?" : ssid, ip);
		menu_nosave();
		ui_item("1", "mode (ap or sta)");
		ui_item("2", "SSID");
		ui_item("3", "passphrase");
		ui_item("4", "channel (SoftAP)");
		ui_item("5", "PMF on/off");
		ui_item("6", "SoftAP IPv4 prefix (24 or 27)");
		ui_item("0", "back");
		int item = menu_pick();
		switch (item) {
		case 0: return;
		case 1:
		case 6:
			if (item == 6) {
				ui_say("  Changing this restarts the SoftAP.");
				ui_say("  /27 allows only .1 through .30.");
			}
			if (cfg_is_ssh() && (item == 1 || !strcmp(mode, "ap"))) {
				ui_say("  You are on SSH: a Wi-Fi change cuts");
				ui_say("  this session.");
				if (!ui_confirm("go on?")) break;
			}
			if (item == 1) menu_choose("wifi_mode", "ap sta", "Wi-Fi mode");
			else menu_choose("wifi_ap_prefix", "24 27", "AP prefix (/27 ends at .30)");
			break;
		case 2: menu_edit("wifi_ssid"); break;
		case 3: menu_edit("wifi_psk"); break;
		case 4: {
			char channel[8] = "";
			if (!ui_touch()) edit("channel","  channel 1..13 (empty cancels): ");
			else if (!ui_adjust("channel", atoi(cfg_get("channel","6")), 1, 13, 1,
					    channel, sizeof(channel))) {
				if (*channel) menu_save("channel", channel);
				else ui_msg("  unchanged");
				ui_pause();
			}
			break;
		}
		case 5: menu_choose("wifi_pmf", "0 1", "PMF"); break;
		}
	}
}

static void keys(int root)
{
	const char *account = root ? "root" : "m5";
	const char *key = root ? "root_authorized_keys" : "authorized_keys";
	const char *home = root ? cfg_env("M5CFG_HOME_ROOT","/root") : cfg_env("M5CFG_HOME_M5","/home/m5");
	char path[M_PATH];
	if (!menu_path(path, home, ".ssh/authorized_keys", "")) return;
	for (;;) {
		unsigned count = 0;
		FILE *f = fopen(path, "r");
		if (f) {
			int c, nonempty = 0;
			while ((c = fgetc(f)) != EOF) {
				if (c == '\n') { count += nonempty; nonempty = 0; }
				else nonempty = 1;
			}
			count += nonempty;
			fclose(f);
		}
		ui_clear();
		ui_say("== SSH keys: %s ==", account);
		ui_say(" installed: %u key(s)", count);
		ui_item("1", "add a key (paste a line)");
		ui_item("2", "remove all");
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1: {
			char line[4096] = "";
			if (!ui_touch()) ui_say("  paste the public key line:");
			if (!ui_ask(ui_touch() ? "paste the key" : "  > ", line, sizeof(line), 0) && *line)
				menu_save(key, line);
			ui_pause();
			break;
		}
		case 2:
			if (ui_confirm(root ? "remove all root keys?" : "remove all m5 keys?"))
				menu_save(key, "");
			ui_pause();
			break;
		}
	}
}

static void system_menu(void)
{
	for (;;) {
		ui_clear();
		cfg_refresh();
		char host[128];
		menu_read("/proc/sys/kernel/hostname", host, sizeof(host));
		ui_say("== System ==");
		ui_say(" hostname: %s", *host ? host : cfg_get("hostname", "?"));
		menu_nosave();
		ui_item("1", "hostname");
		ui_item("2", "m5 password");
		ui_item("3", "root password");
		ui_item("4", "SSH password login on/off");
		ui_item("5", "SSH keys for m5");
		ui_item("6", "SSH keys for root");
		ui_item("0", "back");
		switch (menu_pick()) {
		case 0: return;
		case 1: menu_edit("hostname"); break;
		case 2: menu_edit("password"); break;
		case 3: menu_edit("root_password"); break;
		case 4: menu_choose("ssh_password_auth", "yes no", "SSH password login"); break;
		case 5: keys(0); break;
		case 6: keys(1); break;
		}
	}
}

static int supports_recovery(void)
{
#if M5_TAB5
	char path[M_PATH];
	return cfg_recovery_console() &&
		menu_path(path, cfg_env("M5CFG_ETC_BOARD","/etc/board"), "default-hostname", "") &&
		!access(path, R_OK) && !access(M5_NETWORK, X_OK);
#else
	return 0;
#endif
}

static int run_menu(void)
{
	for (;;) {
		ui_clear();
		char board[128];
		menu_read("/sys/firmware/devicetree/base/model", board, sizeof(board));
		ui_say("== m5-config ==");
		ui_say(" board: %s", *board ? board : "unknown");
		menu_nosave();
		ui_say("%s", "");
		ui_item("1", "Wi-Fi");
		ui_item("2", "System");
		ui_item("3", "Date/time");
		int display = cfg_present("brightness") || cfg_present("text_color");
		int sound = menu_has_sound(), ports = cfg_present("ext5v_en"), ble = !access(BLE, X_OK);
		if (display) ui_item("4", "Display");
		if (sound) ui_item("5", "Sound");
		if (ports) ui_item("6", "Ports");
		if (ble) ui_item("7", "Bluetooth keyboard");
		ui_item("8", "Power");
		ui_item("9", "Status");
		if (supports_recovery()) ui_item("10", "Recovery (experimental)");
		ui_item("0", "exit");

		switch (menu_pick()) {
		case 0: return 0;
		case 1: wifi(); break;
		case 2: system_menu(); break;
		case 3: menu_datetime(); break;
		case 4: if (display) menu_display(); break;
		case 5: if (sound) menu_sound(); break;
		case 6: if (ports) menu_ports(); break;
		case 7: if (ble) menu_ble(); break;
		case 8: menu_power(); break;
		case 9: menu_status(); break;
#if M5_TAB5
		case 10: {
			/* Check at dispatch too. A typed number need not have been visible. */
			if (!supports_recovery()) break;
			char path[201] = "";
			if (ui_touch()) strcpy(path, "/mnt/c6-stock");
			if (ui_ask(ui_touch() ? "Stock bundle directory" :
				   "Stock bundle directory (empty cancels): ", path, sizeof(path), 0) ||
			    !*path || ui_stopped()) break;
			ui_cleanup();
			execl(M5_NETWORK, M5_NETWORK, "c6-stock-restore", path, (char *)NULL);
			fputs("m5-config: cannot start C6 recovery\n", stderr);
			return 1;
		}
#endif
		}
	}
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "_kbdump")) return ui_kbdump();
	if (argc > 2 || (argc == 2 && strcmp(argv[1], "menu"))) return 64;
	if (ui_init()) return 1;
	int rc = run_menu();
	ui_cleanup();
	return ui_stopped() ? 130 : rc;
}
