// SPDX-License-Identifier: GPL-2.0-only
#ifndef M5_RV_H
#define M5_RV_H
/* Linux RV32 NOMMU. No stdio, malloc, thread-local errno or libc startup.
 * raw_call and the vfork trampoline are shared with respawn. */
#include <stddef.h>
#include <asm/unistd.h>
#include <asm/errno.h>
#include <asm/termios.h>
#include <asm/signal.h>
#include <asm/siginfo.h>
#include <linux/stat.h>
#include <linux/fcntl.h>
#include <linux/wait.h>
typedef long ssize_t;
extern long raw_call(long number, ...);
extern int spawn(void *request);
extern int errno;
static inline int check(long n)
{
	if (n >= 0) return n;
	errno = -n;
	return -1;
}
#define open(path, flags, mode) check(raw_call(__NR_openat, AT_FDCWD, path, flags, mode))
#define close(fd) check(raw_call(__NR_close, fd))
#define read(fd,b,n) check(raw_call(__NR_read, fd, b, n))
#define write(fd,b,n) check(raw_call(__NR_write, fd, b, n))
#define ioctl(fd,r,a) check(raw_call(__NR_ioctl, fd, r, a))
#define fchdir(fd) check(raw_call(__NR_fchdir, fd))
#define chdir(dir) check(raw_call(__NR_chdir, dir))
#define getpid() raw_call(__NR_getpid)
#define getuid() raw_call(__NR_getuid)
#define kill(pid,s) check(raw_call(__NR_kill, pid, s))
#define fcntl(fd,cmd,arg) check(raw_call(__NR_fcntl, fd, cmd, arg))
#define pipe2(fds,fl) check(raw_call(__NR_pipe2, fds, fl))
#define dup3(a,b,fl) check(raw_call(__NR_dup3, a, b, fl))
#define execve(path,v,e) check(raw_call(__NR_execve, path, v, e))
static inline char *getcwd(char *b, size_t n) { return check(raw_call(__NR_getcwd,b,n)) < 0 ? NULL : b; }
#define syscall raw_call
#define SYS_getdents64 __NR_getdents64
static inline _Noreturn void _exit(int code)
{
	raw_call(__NR_exit, code);
	__builtin_unreachable();
}
static inline int waitid(int type, int pid, siginfo_t *info, int options)
{
	return check(raw_call(__NR_waitid, type, pid, info, options, 0));
}
void *memset(void *dest, int c, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *a, const char *b);
char *strcat(char *a, const char *b);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
#endif
