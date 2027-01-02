#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Compare scalar parser and lookup tables without executing any input.
# Host runs check the masks, not RV32 instructions. Test the latter on a
# matching CPU using test-fast.c and the guest shell probes.
set -eu
src=${1:?usage: test-fast.sh PATH_TO_SHELL_SRC}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' INT TERM HUP
set -- -std=gnu11 -Wall -Wextra -Werror -O1 -I"$src"
if [ "${SANITIZE:-0}" = 1 ]; then
	set -- "$@" -g -fsanitize=address,undefined -fno-omit-frame-pointer
fi
for mode in 0 1 2; do
	"${CC:-cc}" "$@" -DSH_P4_BITS="$mode" -Dparse="parse$mode" \
		-c "$src/parse.c" -o "$tmp/$mode.o"
done
"${CC:-cc}" "$@" "$tmp/0.o" "$tmp/1.o" "$tmp/2.o" -x c - -o "$tmp/check" <<'C'
#include "shell.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t rnd(void)
{
	static uint32_t x = 42;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return x;
}

const char *sh_getenv(const char *name)
{
	if (!strcmp(name, "LONG")) return "12345678";
	return !strcmp(name, "A") ? "a b c" : "";
}

typedef int parser(const char *, struct pipeline *, int, int);
parser parse0, parse1, parse2;

static int eq(const char *a, const char *b)
{
	return a && b ? !strcmp(a, b) : a == b;
}

static void compare(const struct pipeline *a, const struct pipeline *b)
{
	assert(a->n == b->n);
	for (int i = 0; i < a->n; i++) {
		const struct command *c = a->cmd + i, *d = b->cmd + i;
		assert(c->argc == d->argc && c->append == d->append);
		assert(eq(c->in, d->in) && eq(c->out, d->out));
		for (int j = 0; j <= c->argc; j++)
			assert(eq(c->argv[j], d->argv[j]));
	}
}

int main(void)
{
	static const char chars[] =
		"0123456789 +-ABCDEFabcdefghijklmnopqrsTuvwxyz!@#$%^&*()_+{}[]/?.<>|:;'`~\n\r\t\"\\";
	for (int i = 0; i < 100000; i++) {
		char input[LINE_MAX_SH + 2];
		int n = rnd() % (LINE_MAX_SH + 2);
		for (int k = 0; k < n; k++) {
			if (i % 4 == 0) input[k] = (char)(rnd() % 255 + 1);
			else input[k] = chars[rnd() % (i % 4 == 1 ? 45 : sizeof(chars) - 1)];
		}
		input[n] = 0;
		struct pipeline a, b, c;
		int rc = parse0(input, &a, -3, 400);
		assert(rc == parse1(input, &b, -3, 400));
		assert(rc == parse2(input, &c, -3, 400));
		compare(&a, &b);
		compare(&a, &c);
	}
	puts("PASS: 100000 parser C/bitset differential cases");
	return 0;
}
C
"$tmp/check"
