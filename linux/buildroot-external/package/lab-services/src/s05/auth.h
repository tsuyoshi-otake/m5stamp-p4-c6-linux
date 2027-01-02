/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef S05_AUTH_H
#define S05_AUTH_H
#include "boot.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CREDS P("/boot/credentials.txt")
#define WPA P("/boot/wpa_supplicant.conf")
#define CONFIG_TXT P("/boot/config.txt")
#define BOARD_WIFI P("/etc/board/wpa_supplicant.conf")
#define BOM "\xef\xbb\xbf"

static inline void clear_secret(void *p, size_t n)
{
	volatile unsigned char *b = p;
	while (n--) *b++ = 0;
}

static inline FILE *private_file(const char *name)
{
	int fd = open(name, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
	if (fd < 0) return NULL;
	FILE *f = fdopen(fd, "w");
	if (!f) { close(fd); unlink(name); }
	return f;
}

static inline int publish(FILE *out, const char *tmp, const char *path, int failed)
{
	int bad = failed || ferror(out) || fflush(out) || fsync(fileno(out));
	if (fclose(out) || bad || rename(tmp, path)) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

/* Caller has exclusive access to the mounted image. */
static inline FILE *auth_read(const char *path)
{
	int fd = open(path, O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > 256 * 1024) {
		close(fd);
		errno = EINVAL;
		return NULL;
	}
	FILE *in = fdopen(fd, "r");
	if (!in) close(fd);
	return in;
}
#endif
