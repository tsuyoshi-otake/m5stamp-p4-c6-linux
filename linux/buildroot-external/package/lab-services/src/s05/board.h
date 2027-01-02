/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef S05_BOARD_H
#define S05_BOARD_H
#include "boot.h"
#include <sys/stat.h>

/* Fixed IDs in the M3-lab filesystem and in credentials.sh. */
#define M5_ID 1000
#define UTMP_GID 43
int board_store(const char *path, const char *text);
int board_copy_tree(const char *from, const char *to, int autorun);
#endif
