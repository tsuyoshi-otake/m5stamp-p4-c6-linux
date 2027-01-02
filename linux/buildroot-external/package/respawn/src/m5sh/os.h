// SPDX-License-Identifier: GPL-2.0-only
#ifndef M5_OS_H
#define M5_OS_H
#ifdef M5_RV32
#include "rv.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "shell.h"

int write_bytes(int fd, const char *data, size_t len);
int run_builtin(struct command *cmd, int last, int *leave);
int set_value(const char *key, const char *value);
int signals(int ignore);
int redirect(const struct command *c, int *in, int *out);
int launch(struct pipeline *p);
extern char *environment[];
#endif
