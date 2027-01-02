/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef M5_SHELL_H
#define M5_SHELL_H
#define LINE_MAX_SH 512
#define MAX_ARGS 32
#define MAX_CMDS 6
#define ARENA_SIZE 1536

struct command {
	int argc;
	char *argv[MAX_ARGS+1];
	char *in, *out;
	int append;
};

struct pipeline {
	int n;
	struct command cmd[MAX_CMDS];
	char arena[ARENA_SIZE];
};
int parse(const char *line, struct pipeline *p, int last, int pid);
int edit_line(char *line, const char *prompt);
const char *sh_getenv(const char *name);
int sh_mode(const char *path);
int sh_each(const char *dir, int (*visit)(const char *name, void *data), void *data);
void emit(int fd, const char *s);
extern const char *const builtins[];
#endif
