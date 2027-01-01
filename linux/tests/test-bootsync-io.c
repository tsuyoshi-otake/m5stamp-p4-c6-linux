// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the same bounded I/O used by both bootsyncd watches. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <unistd.h>

static int read_error, write_error;

static ssize_t test_read(int fd, void *buf, size_t size)
{
	if (read_error) {
		errno = read_error;
		read_error = 0;
		return -1;
	}
	return read(fd, buf, size);
}

static ssize_t test_write(int fd, const void *buf, size_t size)
{
	if (write_error) {
		errno = write_error;
		write_error = 0;
		return -1;
	}
	/* Force short writes even on the host's regular files. */
	return write(fd, buf, size > 37 ? 37 : size);
}

#define read test_read
#define write test_write
#include "watch-io.h"
#undef write
#undef read

static void check_format(void)
{
	char expected[128], actual[128];
	const char *fmt = "%s %ld %lu %d %lu";
	int n = snprintf(expected, sizeof(expected), fmt,
			 "x%y", LONG_MIN, ULONG_MAX, INT_MIN, 0UL);
	assert(n > 0 && (size_t)n + 1 < sizeof(actual));
	for (size_t size = 0; size <= (size_t)n + 1; ++size) {
		memset(actual, '#', sizeof(actual));
		assert(format_text(actual, size, fmt,
				   "x%y", LONG_MIN, ULONG_MAX, INT_MIN, 0UL) == n);
		if (size) {
			assert(!memcmp(actual, expected, size - 1));
			assert(actual[size - 1] == '\0');
		}
		assert(actual[size] == '#');
	}
}

static void check_lines(void)
{
	struct reader in;
	char input[sizeof(in.data) + 32], line[sizeof(input)];
	size_t split = sizeof(in.data) - 2;
	memset(input, 'a', split);
	strcpy(input + split, "\nhello\n\nlast");
	write_error = EINTR;
	assert(!write_text("lines", input));
	assert(!reader_open(&in, "lines"));
	read_error = EINTR;
	assert(reader_line(line, sizeof(line), &in));
	assert(strlen(line) == split + 1 && !memcmp(line, input, split + 1));
	/* "hello" crosses the reader buffer and the caller's size limit. */
	assert(reader_line(line, 4, &in) && !strcmp(line, "hel"));
	assert(reader_line(line, sizeof(line), &in) && !strcmp(line, "lo\n"));
	assert(reader_line(line, sizeof(line), &in) && !strcmp(line, "\n"));
	assert(reader_line(line, sizeof(line), &in) && !strcmp(line, "last"));
	assert(!reader_line(line, sizeof(line), &in));
	reader_close(&in);

	assert(!write_text("lines", "ok"));
	assert(!reader_open(&in, "lines"));
	read_error = EIO;
	assert(!reader_line(line, sizeof(line), &in));
	assert(reader_line(line, sizeof(line), &in) && !strcmp(line, "ok"));
	reader_close(&in);
	write_error = ENOSPC;
	assert(write_text("lines", "fail") < 0);
	assert(!unlink("lines"));
	assert(reader_open(&in, "lines") < 0);
}

int main(void)
{
	check_format();
	check_lines();
	puts("PASS: bootsyncd bounded I/O");
	return 0;
}
