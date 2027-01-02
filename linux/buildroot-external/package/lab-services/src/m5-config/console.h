/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef M5_CONFIG_CONSOLE_H
#define M5_CONFIG_CONSOLE_H
/* Match the recovery service's local_console() allowlist. A command over
 * non-PTY SSH can have none of the SSH_* environment variables. */
static inline int cfg_console_device(const char *path)
{
	if (!strcmp(path, "/dev/console")) return 1;
	if (strncmp(path, "/dev/tty", 8)) return 0;
	const char *p = path+8;
	if (p[0] == 'G' && p[1] == 'S') p += 2;
	if (!*p) return 0;
	while (*p >= '0' && *p <= '9') ++p;
	return !*p;
}
#endif
