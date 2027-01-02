// SPDX-License-Identifier: GPL-2.0-only
#ifndef M5_CONFIG_WRITE_H
#define M5_CONFIG_WRITE_H
#include "read.h"
#include <signal.h>

#define same(a,b) (!strcmp((a),(b)))

struct change {
	const char *key, *value;
	int put, menu, touch;
};

extern volatile sig_atomic_t cancelled;
int write_copy(const char *src, const char *dest);
int write_check(struct change *c, int argc, char **argv);
/* 1 changed, 0 unchanged, -1 failed. */
int write_edit(const struct change *c, const char *mount_dir);
#endif
