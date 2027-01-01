// SPDX-License-Identifier: GPL-2.0-only
#ifndef BOOTSYNC_WATCH_IO_H
#define BOOTSYNC_WATCH_IO_H

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

/* No stdio streams or heap on the NOMMU supervisor's idle path. */
struct reader {
	int fd;
	size_t pos, end;
	char data[512];
};

static inline int reader_open(struct reader *in, const char *path)
{
	in->pos = in->end = 0;
	in->fd = open(path, O_RDONLY | O_CLOEXEC);
	return in->fd < 0 ? -1 : 0;
}

static inline void reader_close(struct reader *in)
{
	close(in->fd);
}

static inline char *reader_line(char *buf, size_t size, struct reader *in)
{
	size_t len = 0;
	while (len + 1 < size) {
		if (in->pos == in->end) {
			ssize_t n = read(in->fd, in->data, sizeof(in->data));
			if (n < 0 && errno == EINTR) continue;
			if (n < 0) return NULL;
			if (!n) break;
			in->pos = 0;
			in->end = n;
		}
		buf[len++] = in->data[in->pos++];
		if (buf[len - 1] == '\n') break;
	}
	if (size) buf[len] = 0;
	return len ? buf : NULL;
}

static inline int write_all(int fd, const char *s)
{
	size_t left = strlen(s);
	while (left) {
		ssize_t n = write(fd, s, left);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return -1;
		s += n;
		left -= n;
	}
	return 0;
}

static inline int write_text(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
	if (fd < 0) return -1;
	int rc = write_all(fd, s);
	return close(fd) ? -1 : rc;
}

/* Fixed formats only. Return the full length so callers can reject truncation. */
static inline __attribute__((format(printf, 3, 4)))
int format_text(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	size_t n = 0;
	va_start(ap, fmt);
	while (*fmt) {
		if (*fmt != '%') {
			if (n + 1 < size) buf[n] = *fmt;
			n++;
			fmt++;
			continue;
		}
		fmt++;
		const char *s;
		char digits[3 * sizeof(unsigned long) + 2];
		if (*fmt == 's') {
			s = va_arg(ap, const char *);
		} else {
			int wide = *fmt == 'l';
			if (wide) fmt++;
			unsigned long u;
			int negative = 0;
			if (*fmt == 'd') {
				long v = wide ? va_arg(ap, long) : va_arg(ap, int);
				negative = v < 0;
				u = negative ? 0UL - (unsigned long)v : (unsigned long)v;
			} else if (*fmt == 'u' && wide) {
				u = va_arg(ap, unsigned long);
			} else {
				va_end(ap);
				if (size) buf[0] = 0;
				return -1;
			}
			char *p = digits + sizeof(digits);
			*--p = 0;
			do {
				*--p = '0' + u % 10;
				u /= 10;
			} while (u);
			if (negative) *--p = '-';
			s = p;
		}
		fmt++;
		while (*s) {
			if (n + 1 < size) buf[n] = *s;
			n++;
			s++;
		}
	}
	va_end(ap);
	if (size) buf[n < size ? n : size - 1] = 0;
	return (int)n;
}

/* Keep a log record together when workers share the console. */
#define WATCH_LOG_SIZE 384
static inline void watch_log(const char *s)
{
	char record[sizeof("[bootsync] \n") + WATCH_LOG_SIZE];
	format_text(record, sizeof(record), "[bootsync] %s\n", s);
	write_all(STDOUT_FILENO, record);
}

#endif
