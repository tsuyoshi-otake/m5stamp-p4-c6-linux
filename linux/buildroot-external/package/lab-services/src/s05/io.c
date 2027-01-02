// SPDX-License-Identifier: GPL-2.0-only
#include "boot.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

void boot_log(const char *fmt,...)
{
	va_list ap;
	va_start(ap,fmt);
	vprintf(fmt,ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

int write_all(int fd, const void *src, size_t len)
{
	const char *buf = src;
	while (len) {
		ssize_t written = write(fd,buf,len);
		if (written < 0 && errno == EINTR) continue;
		if (written <= 0) return -1;
		buf += written;
		len -= written;
	}
	return 0;
}

int write_text(const char *path, const char *text, mode_t mode)
{
	int fd = open(path,O_WRONLY|O_CLOEXEC|O_NOFOLLOW|O_TRUNC|O_CREAT,mode);
	if (fd < 0) return -1;
	int bad = write_all(fd,text,strlen(text));
	return close(fd) || bad ? -1 : 0;
}

int copy_file(const char *src, const char *dst, mode_t mode)
{
	int in = open(src,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
	if (in < 0) return -1;
	struct stat st;
	if (fstat(in,&st) || !S_ISREG(st.st_mode)) { close(in); return -1; }
	int out = open(dst,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW|O_CLOEXEC,mode);
	if (out < 0) { close(in); return -1; }
	int bad = 0;
	char buf[4096];
	off_t count = 0;
	for (;;) {
		ssize_t n = read(in,buf,sizeof(buf));
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 || n > st.st_size-count || write_all(out,buf,n)) { bad = 1; break; }
		if (!n) break;
		count += n;
	}
	if (close(in) || count != st.st_size) bad = 1;
	if (close(out)) bad = 1;
	if (bad) unlink(dst);
	return bad ? -1 : 0;
}

/* Resolve all paths and descriptors before vfork on NOMMU. */
static pid_t child(char *const args[], const int streams[3])
{
	pid_t pid = vfork();
	if (!pid) {
		for (int i = 0; i < 3; i++)
			if (streams[i] >= 0 && dup2(streams[i],i) < 0) _exit(126);
		execv(args[0],args);
		_exit(127);
	}
	return pid;
}

static int execute(char *const args[], int in, int out, int err, char *buf, size_t cap)
{
	int fds[2], nullfd = -1;
	if (buf && (!cap || pipe2(fds,O_CLOEXEC))) return 126;
	if (buf) out = fds[1];
	if (in == QUIET || out == QUIET || err == QUIET) {
		nullfd = open("/dev/null",O_RDWR|O_CLOEXEC);
		if (nullfd < 0) {
			if (buf) { close(fds[0]); close(fds[1]); }
			return 126;
		}
	}
	int streams[] = {in,out,err};
	for (int i = 0; i < 3; ++i)
		if (streams[i] == QUIET) streams[i] = nullfd;
	pid_t pid = child(args,streams);
	if (nullfd >= 0) close(nullfd);
	int bad = 0, status;
	if (buf) {
		close(fds[1]);
		size_t used = 0;
		for (;;) {
			char block[256];
			ssize_t n = read(fds[0],block,sizeof(block));
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) { if (n < 0) bad = 1; break; }
			if ((size_t)n >= cap-used || memchr(block,0,n)) bad = 1;
			if (!bad) { memcpy(buf+used,block,n); used += n; }
		}
		buf[used] = 0;
		close(fds[0]);
	}
	if (pid < 0) return 126;
	while (waitpid(pid,&status,0)<0)
		if (errno != EINTR) return 126;
	if (bad || !WIFEXITED(status)) return 126;
	return WEXITSTATUS(status);
}

int run_cmd(char *const args[], int in, int out, int err)
{
	return execute(args,in,out,err,NULL,0);
}

int capture_input(char *const args[], int in, char *buf, size_t cap)
{
	return execute(args,in,QUIET,QUIET,buf,cap);
}

int capture_cmd(char *const args[], char *buf, size_t cap)
{
	return capture_input(args,QUIET,buf,cap);
}
