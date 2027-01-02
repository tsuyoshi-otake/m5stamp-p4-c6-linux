/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SYSINFO_H
#define SYSINFO_H
#include <stddef.h>
#include <stdint.h>
#include <asm/unistd.h>
#include <asm/errno.h>
#ifndef ROOT
#define ROOT ""
#endif
#define P(path) ROOT path
long call6(long nr, long a, long b, long c, long d, long e, long f);
#define SC(n,a,b,c,d,e,f) call6(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f))
extern unsigned char scratch[8192] __attribute__((aligned(8)));
int available(const char *path, int mode);
int dir_ok(const char *path);
int regular(const char *path);
int open_read(const char *path);
int read_fd(int fd, void *p, size_t n);
int close_fd(int fd);
int entries(const char *dir, int (*visit)(const char *,void *), void *ctx);
void out(const char *s);
void emit(const void *p, size_t n);
int flush(void);
void number(unsigned n);
void hexbyte(unsigned n, int uppercase);
size_t len(const char *s);
int eq(const char *a, const char *b);
void *memcpy(void *dest,const void *src,size_t n);
void *memset(void *dest,int value,size_t n);
int memcmp(const void *a,const void *b,size_t n);
void wifi(void);
void usb(void);
void recent(void);
void crashes(void);
#endif
