// SPDX-License-Identifier: GPL-2.0-only
/* Parse a complete interactive pipeline before opening files or starting
 * children. A return of -2 requests the original line be run by /bin/sh.
 * Errors and overflows return -1 and must never trigger a retry. */
#include "shell.h"
#include "fast.h"
#ifdef M5_RV32
#include "rv.h"
#else
#include <string.h>
#endif

struct lexer {
	const char *s;
	char *next, *end, *word;
	struct command *cmd;
	char **redirect;
	int last, pid;
};

static int digit(char c)
{
	return c >= '0' && c <= '9';
}

static int letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static const char *name_end(const char *s)
{
	if (letter(*s)) {
		do ++s; while (letter(*s) || digit(*s));
	}
	return s;
}

static int put(struct lexer *l, char c)
{
	if (l->next == l->end) return -1;
	if (!l->word) l->word = l->next;
	*l->next++ = c;
	return 0;
}

static int finish(struct lexer *l)
{
	if (!l->word) return 0;
	if (put(l, 0)) return -1;
	if (l->redirect) {
		if (*l->redirect) return -1; /* Ambiguous redirection. */
		*l->redirect = l->word;
	} else {
		if (l->cmd->argc == MAX_ARGS) return -1;
		l->cmd->argv[l->cmd->argc++] = l->word;
	}
	l->word = NULL;
	return 0;
}

static int number(struct lexer *l, int n)
{
	char digits[10];
	unsigned v = (unsigned)n;
	int i = 0;
	if (n < 0) {
		if (put(l, '-')) return -1;
		v = 0U - v;
	}
	do {
		digits[i++] = '0' + v % 10;
		v /= 10;
	} while (v);
	while (i) if (put(l, digits[--i])) return -1;
	return 0;
}

/* The value is data: never feed it back into the lexer. Only unquoted
 * expansions split into fields, and an empty quoted field still exists. */
static int expand(struct lexer *l, int quoted, int assignment)
{
	const char *s = l->s;
	int braces = *s == '{';
	if (braces) ++s;
	const char *end = name_end(s);
	int special = *s == '?' || *s == '$';
	if (special) ++end;
	if (s == end) {
		if (braces || (*s && (digit(*s) || strchr("(@*#!-", *s) ||
		                     (!quoted && (*s == '\'' || *s == '"')))))
			return -2;
		return put(l, '$');
	}
	if (braces && *end != '}') return -2;
	l->s = end + braces;
	if (special) return number(l, *s == '?' ? l->last : l->pid);

	/* Borrow the unused end of the arena for the name, not another
	 * LINE_MAX_SH bytes of bFLT stack. */
	size_t n = end - s;
	if ((size_t)(l->end - l->next) <= n) return -1;
	memcpy(l->next, s, n);
	l->next[n] = 0;
	const char *v = sh_getenv(l->next);
	if (!v) return 0;
	for (; *v; ++v) {
		if (!quoted && !assignment && (*v == ' ' || *v == '\t' || *v == '\n')) {
			if (finish(l)) return -1;
		} else if (put(l, *v)) return -1;
	}
	return 0;
}

static int keyword(const char *s, size_t n)
{
	static const char *const words[] = {
		"while", "until", "if", "for", "case", "do", "done", "in",
		"then", "fi", "else", "elif", "esac", "{", "}", "!", "time", NULL
	};
	if (n > 5) return 0;
	for (unsigned i = 0; words[i]; ++i)
		if (*s == words[i][0] && !strncmp(s, words[i], n) && !words[i][n]) return 1;
	return 0;
}

static int token(struct lexer *l)
{
	const char *start = l->s;
	struct command *cmd = l->cmd;
	int first = !l->redirect && !cmd->argc;
	int assignment = 0;
	if (digit(*start)) {
		const char *q = start;
		do ++q; while (digit(*q));
		if (*q == '<' || *q == '>') return -2;
	}
	if (letter(*start) && (first || (!l->redirect && !strcmp(cmd->argv[0], "export")))
	    && *name_end(start) == '=') {
		if (first) return -2;
		assignment = 1;
	}
	char quote = 0;
	while (*l->s) {
#if SH_P4_BITS
		/* Copy an ordinary unquoted run without repeating the expansion
		 * and quote checks or calling put() for every byte. */
		if (!quote) {
			const char *s = l->s;
			char *out = l->next;
			while (sh_plain((unsigned char)*s)) {
				if (out == l->end) return -1;
				*out++ = *s++;
			}
			if (s != l->s) {
				if (!l->word) l->word = l->next;
				l->next = out;
				l->s = s;
				if (!*s) break;
			}
		}
#endif
		char c = *l->s;
		if (!quote && sh_delimiter((unsigned char)c)) break;
		++l->s;
		if (c == quote) {
			quote = 0;
		} else if (!quote && (c == '\'' || c == '"')) {
			if (!l->word) l->word = l->next;
			quote = c;
		} else if (quote != '\'' && c == '\\') {
			if (!*l->s) return -1;
			if (!quote || strchr("\"$\\`", *l->s)) c = *l->s++;
			if (put(l, c)) return -1;
		} else if (quote != '\'' && c == '$') {
			int rc = expand(l, quote, assignment);
			if (rc) return rc;
		} else if ((quote != '\'' && c == '`') ||
			   (!quote && (c == '*' || c == '?' || c == '[' ||
			               c == '(' || c == ')' || (c == '~' && l->s == start + 1)))) {
			return -2;
		} else if (put(l, c)) return -1;
	}
	if (quote) return -1;
	if (first && keyword(start, l->s - start)) return -2;
	if (finish(l)) return -1;
	if (l->redirect && !*l->redirect) return -1;
	l->redirect = NULL;
	return 0;
}

int parse(const char *line, struct pipeline *p, int last, int pid)
{
	p->n = 0;
	for (size_t i = 0; line[i]; ++i)
		if (i >= LINE_MAX_SH || line[i] == '\n' || line[i] == '\r') return -1;
	struct lexer l = {
		.s = line, .next = p->arena, .end = p->arena + sizeof(p->arena),
		.cmd = p->cmd, .last = last, .pid = pid
	};
	int n = 1;
	memset(l.cmd, 0, sizeof(*l.cmd));
	for (;;) {
		while (*l.s == ' ' || *l.s == '\t') ++l.s;
		char c = *l.s;
		if (!c || c == '#') break;
		if (c == ';' || c == '&' || (c == '|' && l.s[1] == '|')) return -2;
		if (c == '|') {
			if (l.redirect || !l.cmd->argc || n == MAX_CMDS) return -1;
			++l.s;
			++n;
			++l.cmd;
			memset(l.cmd, 0, sizeof(*l.cmd));
		} else if (c == '<' || c == '>') {
			if (l.redirect) return -1;
			++l.s;
			if (*l.s == '&' || (c == '<' && (*l.s == '<' || *l.s == '>'))) return -2;
			l.redirect = c == '<' ? &l.cmd->in : &l.cmd->out;
			if (*l.redirect) return -1;
			if (c == '>' && *l.s == '>') {
				l.cmd->append = 1;
				++l.s;
			}
		} else {
			int rc = token(&l);
			if (rc) return rc;
		}
	}
	if (l.redirect) return -1;
	if (!l.cmd->argc)
		return n == 1 && !l.cmd->in && !l.cmd->out ? 0 : -1;
	p->n = n;
	return 0;
}
