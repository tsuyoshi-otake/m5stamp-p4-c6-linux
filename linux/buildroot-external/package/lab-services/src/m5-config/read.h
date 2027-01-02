/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef M5_READ_H
#define M5_READ_H
#ifdef CFG_RAW
#include "rv.h"
extern char **cfg_environment;
#define cfg_syscall raw_call
#define R_DIRENTS __NR_getdents64
#define R_ACCESS __NR_faccessat
#else
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#define cfg_syscall syscall
#define R_DIRENTS SYS_getdents64
#define R_ACCESS SYS_faccessat
#endif
#include "config.h"
#define CFG_PATH 1024
int cfg_index(const char *key);
const char *cfg_name(unsigned index);
int cfg_select(unsigned wanted);
int cfg_path(char *out, const char *dir, const char *name);
int cfg_access(const char *path, int mode);
int cfg_keypath(char *out, const char *name);
#endif
