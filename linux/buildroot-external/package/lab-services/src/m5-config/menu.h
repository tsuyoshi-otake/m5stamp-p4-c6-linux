/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef M5_CFG_MENU_H
#define M5_CFG_MENU_H
#include "config.h"
#include "ui.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef M5_NETWORK
#define M5_NETWORK "/etc/init.d/S40network"
#endif
#define SYS cfg_env("M5CFG_SYS_BOARD", "/sys/kernel/board")
#define STATUS cfg_env("M5CFG_STATUS_TXT", "/run/status.txt")
#define RUN cfg_env("M5CFG_RUN_DIR", "/run")
#define SYSINFO cfg_env("M5CFG_SYSINFO", "/usr/sbin/sysinfo")
#define M_PATH 512
#define ARGS(...) ((const char *const[]){__VA_ARGS__, NULL})
#define WRITER cfg_env("M5CFG_WRITER", "/usr/lib/board/m5-config-write")
#define BLE cfg_env("M5CFG_BLE_KBD", "/usr/bin/ble-kbd")
enum { QUIET = -2, INHERIT = -1 };
int menu_exec(const char *const args[], int input, int output, int background);
int menu_temp(char *name);
int menu_path(char *path, const char *root, const char *name, const char *leaf);
int menu_read(const char *path, char *buf, size_t cap);
int menu_pick(void);
void menu_nosave(void);
int menu_reason(char *reason, size_t cap);
void menu_datetime(void);
void menu_power(void);
void menu_status(void);
int menu_has_sound(void);
int menu_save(const char *key, const char *value);
void menu_edit(const char *key);
void menu_choose(const char *key, const char *options, const char *label);
void menu_display(void);
void menu_ports(void);
void menu_ble(void);
void menu_sound(void);
#endif
