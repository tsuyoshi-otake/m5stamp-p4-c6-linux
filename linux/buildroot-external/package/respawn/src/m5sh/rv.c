// SPDX-License-Identifier: GPL-2.0-only
#include "rv.h"
int errno;

void *memset(void *dest, int c, size_t n)
{
	unsigned char *p = dest;
	while (n--) *p++ = c;
	return dest;
}

void *memcpy(void *dest, const void *src, size_t n)
{
	char *to = dest;
	const char *from = src;
	while (n--) *to++ = *from++;
	return dest;
}

void *memmove(void *dest, const void *src, size_t n)
{
	char *to = dest;
	const char *from = src;
	if ((unsigned long)dest <= (unsigned long)src) {
		for (size_t i = 0; i < n; ++i) to[i] = from[i];
		return dest;
	}
	while (n) { --n; to[n] = from[n]; }
	return dest;
}

size_t strlen(const char *s)
{
	const char *p = s;
	while (*p) ++p;
	return p - s;
}

int strncmp(const char *a, const char *b, size_t n)
{
	while (n && *a && *a == *b) { ++a; ++b; --n; }
	return n ? (unsigned char)*a - (unsigned char)*b : 0;
}

int strcmp(const char *a, const char *b)
{
	return strncmp(a, b, (size_t)-1);
}

char *strcpy(char *a, const char *b)
{
	return memcpy(a, b, strlen(b) + 1);
}

char *strcat(char *a, const char *b)
{
	strcpy(a + strlen(a), b);
	return a;
}

char *strchr(const char *s, int c)
{
	do if (*s == (char)c) return (char *)s; while (*s++);
	return NULL;
}

char *strrchr(const char *s, int c)
{
	char *p = NULL;
	do if (*s == (char)c) p = (char *)s; while (*s++);
	return p;
}
