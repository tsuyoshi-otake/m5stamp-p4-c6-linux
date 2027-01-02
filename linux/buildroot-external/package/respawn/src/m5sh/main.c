// SPDX-License-Identifier: GPL-2.0-only
/* A bounded interactive front end. Never install it as /bin/sh. */
#include "os.h"

#define ENV_COUNT 128
char *environment[ENV_COUNT + 1];
static char changes[4096];
static size_t used;

static int slot(const char *key, size_t len)
{
	int i = 0;
	while (environment[i]) {
		if (!strncmp(key, environment[i], len) && environment[i][len] == '=') break;
		i++;
	}
	return i;
}

const char *sh_getenv(const char *key)
{
	size_t len = strlen(key);
	const char *entry = environment[slot(key, len)];
	return entry ? entry + len + 1 : NULL;
}

/* Keep the original environment in place. Compact only edited values on
 * replacement, so repeated cd/export cannot consume a slot per command. */
int set_value(const char *key, const char *value)
{
	size_t len = strlen(key), size = len + 2 + strlen(value);
	int id = slot(key, len);
	char *old = environment[id];
	int own = (unsigned long)old >= (unsigned long)changes &&
		  (unsigned long)old < (unsigned long)(changes + used);
	size_t drop = own ? strlen(old) + 1 : 0;
	if (id == ENV_COUNT || size > sizeof(changes) - used + drop) return -1;
	if (drop) {
		used -= drop;
		memmove(old, old + drop, changes + used - old);
		for (int i = 0; environment[i]; i++) {
			unsigned long at = (unsigned long)environment[i];
			if (at > (unsigned long)old && at < (unsigned long)(changes + used + drop))
				environment[i] -= drop;
		}
	}
	char *dest = changes + used;
	environment[id] = dest;
	memcpy(dest, key, len);
	dest[len] = '=';
	strcpy(dest + len + 1, value);
	used += size;
	return 0;
}

int write_bytes(int fd, const char *data, size_t len)
{
	while (len) {
		ssize_t n = write(fd, data, len);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return -1;
		len -= n;
		data += n;
	}
	return 0;
}

void emit(int fd, const char *s)
{
	write_bytes(fd, s, strlen(s));
}

static const char *prompt(char *buf)
{
	const char *ps = sh_getenv("PS1");
	if (ps && strcmp(ps, "# ") && strcmp(ps, "$ ")) return ps;
	if (!ps) ps = getuid() ? "$ " : "# ";
	const char *home = sh_getenv("HOME");
	if (!getcwd(buf, LINE_MAX_SH)) return ps;
	if (home && !strcmp(home, buf)) strcpy(buf, "~");
	strcat(buf, " ");
	strcat(buf, ps);
	return buf;
}

static int run(char *line, int last, int *leave)
{
	struct pipeline p;
	int rc = parse(line, &p, last, getpid());
	/* Pipeline stages that require shell state must run in a subshell.
	 * A named pipe can block on open. Keep that wait in an interruptible
	 * child, never in the parent holding the interactive terminal. */
	for (int i = 0; !rc && i < p.n; i++) {
		struct command *c = p.cmd + i;
		const char *name = c->argv[0];
		if ((p.n > 1 && (!strcmp(name, "export") || !strcmp(name, "cd") ||
				 !strcmp(name, "exit"))) ||
		    (c->in && S_ISFIFO(sh_mode(c->in))) || (c->out && S_ISFIFO(sh_mode(c->out))))
			rc = -2;
	}
	/* Delegate a whole extended command before opening any redirection.
	 * Never retry an already-started command in a second interpreter. */
	if (rc == -2) {
		p.n = 1;
		p.cmd[0] = (struct command){ .argc = 3, .argv = {"/bin/sh", "-c", line} };
	} else if (rc) {
		emit(2, "m5sh: invalid command or limit exceeded\n");
		return 2;
	}
	if (!p.n) return last;
	if (p.n == 1) {
		int result = run_builtin(p.cmd, last, leave);
		if (result >= 0) return result;
	}
	return launch(&p);
}

int main(int argc, char **argv, char **envp)
{
	for (int i = 0; envp[i]; ++i) {
		if (i == ENV_COUNT) {
			emit(2, "m5sh: too many environment entries\n");
			return 1;
		}
		environment[i] = envp[i];
	}
	if (argc != 1) {
		emit(2, "usage: m5sh (interactive only)\n");
		return 2;
	}
	(void)argv;
	if (signals(1)) return 1;
	char line[LINE_MAX_SH + 1], ps[LINE_MAX_SH + 5];
	int last = 0, leave = 0;
	while (!leave) {
		int n = edit_line(line, prompt(ps));
		if (n == -1) break;
		if (n < 0) {
			last = n == -2 ? 130 : 2;
			if (n == -3) emit(2, "m5sh: invalid or oversized line discarded\n");
			continue;
		}
		if (n) last = run(line, last, &leave);
	}
	return last;
}
