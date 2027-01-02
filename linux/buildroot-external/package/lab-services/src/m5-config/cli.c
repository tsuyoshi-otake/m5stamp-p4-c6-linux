// SPDX-License-Identifier: GPL-2.0-only
/* The installed command handles read-only requests without a shell or libc.
 * Replace the process for writes and interactive sessions. */
#include "read.h"

#ifdef CFG_RAW
char **cfg_environment;
#endif

static int output(int fd, const char *s, size_t n)
{
	while (n) {
		ssize_t k = write(fd, s, n);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) return 1;
		s += k;
		n -= k;
	}
	return 0;
}

static int say(int fd, const char *s)
{
	return output(fd, s, strlen(s));
}

static int error(const char *s, int status)
{
	say(2, "m5-config: ");
	say(2, s);
	say(2, "\n");
	return status;
}

static int usage(void)
{
	say(2, "usage:\n"
	       "  m5-config                  interactive settings menu\n"
	       "  m5-config list             managed keys and current values\n"
	       "  m5-config get KEY...       values in argument order (secrets masked)\n"
	       "  m5-config set KEY VALUE    validate, write, save to flash, apply\n"
	       "                             (returns when the change is live)\n"
	       "  m5-config set KEY \"\"       remove the key where valid\n"
	       "  m5-config set KEY -        read the value from stdin (secrets)\n"
#if M5_TAB5
	       "  m5-config check-c6 DIR     check a prepared Tab5 stock bundle\n"
	       "  m5-config restore-c6 DIR   experimental local-console recovery\n"
#endif
	       "set exits 0 saved, 1 rejected, 2 not saved (#43), 3 unconfirmed.\n");
	return 64;
}

/* Only explicit single-key reads emit the public key file. */
static int keyfile(const char *key, int count_only)
{
	char path[CFG_PATH], buf[1024];
	if (cfg_keypath(path, key)) return 1;
	int fd = open(path, O_RDONLY | O_CLOEXEC, 0);
	int any = 0, nonempty = 0, rc = 0;
	unsigned count = 0;
	if (fd >= 0) {
		for (;;) {
			int n = read(fd, buf, sizeof(buf));
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) { rc = (n < 0); break; }
			any = 1;
			if (!count_only) {
				if (output(1, buf, n)) { rc = 1; break; }
				continue;
			}
			for (int j = 0; j < n; ++j) {
				if (buf[j] == '\n') { count += nonempty; nonempty = 0; }
				else nonempty = 1;
			}
		}
		close(fd);
	}
	if (rc) return 1;
	if (!count_only) return any ? 0 : say(1, "no keys\n");
	count += nonempty;
	char digits[11];
	unsigned i = sizeof(digits);
	do {
		digits[--i] = '0' + count % 10;
		count /= 10;
	} while (count);
	return output(1, digits + i, sizeof(digits)-i) || say(1, " key(s)\n");
}

static int is_file_key(const char *key)
{
	return !strcmp(key, "authorized_keys") || !strcmp(key, "root_authorized_keys");
}

static int read_keys(int n, char **args, int list)
{
	unsigned mask = 0;
	for (int j = 0; j < n; j++) {
		const char *key = args[j];
		int i = cfg_index(key);
		if (i < 0) {
			if (n > 1) return error("unknown key in batch", 64);
			const char *why = cfg_explain(key);
			if (why) { say(2, why); say(2, "\n"); }
			say(2, "m5-config: unknown key '");
			say(2, key);
			say(2, "'\n");
			return 1;
		}
		if (is_file_key(key)) {
			if (n > 1) return error("read authorized_keys or root_authorized_keys individually", 64);
			return keyfile(key, 0);
		}
		mask |= 1u << i;
	}
	if (cfg_select(list ? ~0u : mask)) return error("configuration read failed or value too long", 1);
	for (int j = 0; ; ++j) {
		const char *key = list ? cfg_name(j) : (j < n ? args[j] : NULL);
		if (!key) break;
		if (list) {
			if (!cfg_present(key)) continue;
			if (say(1, key) || say(1, " = ")) return 1;
			if (is_file_key(key)) {
				if (keyfile(key, 1)) return 1;
				continue;
			}
		}
		const char *s;
		if (list && cfg_secret(key)) s = *cfg_get(key, "") ? "(set)" : "(unset)";
		else if (list && !strcmp(key, "wifi_mode") && !*cfg_get(key, "")) s = "(unset)";
		else s = cfg_display(key);
		if (say(1, s) || say(1, "\n")) return 1;
	}
	return 0;
}

int main(int argc, char **argv, char **envp)
{
#ifdef CFG_RAW
	cfg_environment = envp;
#endif
	const char *op = argc > 1 && *argv[1] ? argv[1] : "menu";
	if (!strcmp(op, "get")) return argc < 3 ? usage() : read_keys(argc-2, argv+2, 0);
	if (!strcmp(op, "list")) return read_keys(0, NULL, 1);
#if M5_TAB5
	if (!strcmp(op, "check-c6") || !strcmp(op, "restore-c6")) {
		char path[CFG_PATH];
		if (argc != 3) return usage();
		if (!cfg_recovery_console()) return error("use a local console, not SSH", 1);
		if (cfg_path(path, cfg_env("M5CFG_ETC_BOARD", "/etc/board"), "default-hostname") ||
		    !cfg_access(path, 4) || !cfg_access("/etc/init.d/S40network", 1))
			return error("C6 recovery is Tab5 only", 1);
		argv[0] = "/etc/init.d/S40network";
		argv[1] = *op == 'c' ? "c6-stock-check" : "c6-stock-restore";
		execve(argv[0], argv, envp);
		return error("cannot start C6 service", 1);
	}
#endif
	const char *tool;
	if (!strcmp(op, "set")) {
		if (argc < 3 || argc > 4) return usage();
		if (argc == 3) {
#ifdef CFG_RAW
			struct termios term;
			if (ioctl(0, TCGETS, &term)) return usage();
#else
			if (!isatty(0)) return usage();
#endif
		}
		tool = "/usr/lib/board/m5-config-write";
	} else if (!strcmp(op, "menu") || !strcmp(op, "_kbdump")) {
		tool = "/usr/lib/board/m5-config-menu";
	} else return usage();
#ifndef CFG_RAW
	tool = cfg_env(!strcmp(op, "set") ? "M5CFG_WRITER" : "M5CFG_MENU", tool);
#endif
	execve(tool, argv, envp);
	return error("cannot start settings helper", 1);
}
