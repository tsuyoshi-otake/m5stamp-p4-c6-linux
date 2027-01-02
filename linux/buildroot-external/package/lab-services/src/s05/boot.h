/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef S05_BOOT_H
#define S05_BOOT_H
#include <stddef.h>
#include <sys/types.h>
#ifndef ROOT
#define ROOT ""
#endif
#define P(path) ROOT path
#ifndef M5_TAB5
#define M5_TAB5 0
#endif
#define ARGS(...) ((char *const[]){__VA_ARGS__,NULL})
#define INHERIT (-1)
#define QUIET (-2)
void boot_log(const char *fmt, ...) __attribute__((format(printf,1,2)));
/* args[0] is executable path. QUIET uses /dev/null. Pass real FDs for redirection. */
int run_cmd(char *const args[], int in, int out, int err);
/* Capture stdout, NUL terminate, suppress stderr, return exit status. */
int capture_cmd(char *const args[], char *buf, size_t cap);
int write_all(int fd, const void *buf, size_t n);
int write_text(const char *path, const char *text, mode_t mode);
int copy_file(const char *src, const char *dst, mode_t mode);
int board_reg(unsigned long offset, unsigned *value, int writing);
int capture_input(char *const args[], int in, char *buf, size_t cap);
int setup_ram(void);
int classify(char *word, size_t cap);
int open_drive(void);
void boot_fail(const char *reason);
int close_drive(int ready, int modified);
int processed(void);
int init_defaults(void);
int init_credentials(void);
void apply_accounts(void);
void start_programs(void);
void wake_setup(void);
void finish_board(int drive_ready);
int stage_files(void);
#endif
