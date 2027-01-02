// SPDX-License-Identifier: GPL-2.0-only
#include "info.h"
#include <linux/stat.h>
#include <linux/fcntl.h>
#ifndef M5_RV32
#include <errno.h>
#include <unistd.h>
#endif

/* A single, fixed workspace. Network, log and pstore never overlap. */
unsigned char scratch[8192] __attribute__((aligned(8)));

long call6(long nr, long a, long b, long c, long d, long e, long f)
{
#ifdef M5_RV32
	register long a0 __asm__("a0")=a, a1 __asm__("a1")=b, a2 __asm__("a2")=c;
	register long a3 __asm__("a3")=d, a4 __asm__("a4")=e, a5 __asm__("a5")=f;
	register long a7 __asm__("a7")=nr;
	__asm__ volatile("ecall" : "+r"(a0) : "r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7) : "memory");
	return a0;
#else
	long ret=syscall(nr,a,b,c,d,e,f);
	return ret<0 ? -errno : ret;
#endif
}

#ifdef M5_RV32
void *memcpy(void *dest, const void *src, size_t n)
{
	unsigned char *d=dest;
	const unsigned char *s=src;
	while (n--) *d++=*s++;
	return dest;
}

void *memset(void *dest, int c, size_t n)
{
	unsigned char *d=dest;
	while (n--) *d++=c;
	return dest;
}

int memcmp(const void *left, const void *right, size_t n)
{
	const unsigned char *a=left,*b=right;
	while (n--) {
		if (*a!=*b) return *a-*b;
		a++; b++;
	}
	return 0;
}
#endif

size_t len(const char *s)
{
	const char *p=s;
	while (*p) ++p;
	return p-s;
}

int eq(const char *a, const char *b)
{
	while (*a && *a==*b) { a++; b++; }
	return *a==*b;
}

int available(const char *path, int mode)
{
	return !SC(__NR_faccessat,AT_FDCWD,path,mode,0,0,0);
}

static int type_is(const char *path, unsigned type)
{
	struct statx st;
	return !SC(__NR_statx,AT_FDCWD,path,0,STATX_TYPE,&st,0) &&
		(st.stx_mode & 0170000)==type;
}

int dir_ok(const char *path)
{
	return type_is(path,0040000) && available(path,1);
}

int regular(const char *path) { return type_is(path,0100000); }

static int open_at(const char *path, int flags)
{
	long fd;
	do fd=SC(__NR_openat,AT_FDCWD,path,flags|O_NONBLOCK|O_CLOEXEC,0,0,0);
	while (fd==-EINTR);
	return fd;
}

int open_read(const char *path) { return open_at(path,O_RDONLY); }
int close_fd(int fd) { return SC(__NR_close,fd,0,0,0,0,0); }

int read_fd(int fd, void *p, size_t n)
{
	long r;
	do r=SC(__NR_read,fd,p,n,0,0,0); while (r==-EINTR);
	return r;
}

/* getdents64 is the same wire format on the RV32 target and host. */
int entries(const char *dir, int (*visit)(const char *,void *), void *ctx)
{
	int fd=open_at(dir,O_DIRECTORY);
	if (fd<0) return -1;
	int rc=0;
	unsigned char block[512];
	while (!rc) {
		long n=SC(__NR_getdents64,fd,block,sizeof(block),0,0,0);
		if (n==-EINTR) continue;
		if (n<=0) { if (n<0) rc=-1; break; }
		for (long pos=0;pos<n && !rc;) {
			const unsigned char *p=block+pos;
			if (n-pos<20) { rc=-1; break; }
			unsigned bytes=p[16]+256u*p[17];
			if (bytes<20 || bytes>(unsigned long)(n-pos)) { rc=-1; break; }
			unsigned i=19;
			while (i<bytes && p[i]) ++i;
			if (i==bytes) { rc=-1; break; }
			if (p[19]!='.') rc=visit((const char *)p+19,ctx);
			pos+=bytes;
		}
	}
	close_fd(fd);
	return rc;
}

static char buffer[1024];
static size_t used;
static int failed;

static void send_all(const char *s,size_t n)
{
	while (n && !failed) {
		long r=SC(__NR_write,1,s,n,0,0,0);
		if (r==-EINTR) continue;
		if (r<=0) { failed=1; break; }
		s+=r;
		n-=r;
	}
}

int flush(void)
{
	send_all(buffer,used);
	used=0;
	return failed;
}

void emit(const void *p,size_t n)
{
	if (n>sizeof(buffer)-used) flush();
	if (n>=sizeof(buffer)) send_all(p,n);
	else if (n) { memcpy(buffer+used,p,n); used+=n; }
}

void out(const char *s) { emit(s,len(s)); }

void number(unsigned n)
{
	char v[10];
	size_t i=sizeof(v);
	do { v[--i]='0'+n%10; n/=10; } while (n);
	emit(v+i,sizeof(v)-i);
}

void hexbyte(unsigned n,int uppercase)
{
	const char *hex=uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
	char b[2]={hex[n>>4 & 15],hex[n & 15]};
	emit(b,2);
}
